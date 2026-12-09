---------------------- MODULE TopLevelInstanceBuffer -----------------------
(***************************************************************************)
(* Buffer-driven TLAS builds and updates from GPU-written 64-byte instance *)
(* records, BLAS backing-storage lease reservation across logical BLAS     *)
(* destruction, per-recording consumer/producer execution tracking with    *)
(* same-recording read-before-in-place-update barrier ordering, and        *)
(* conditional-execution scope rejection.                                  *)
(*                                                                         *)
(* Native correspondence:                                                  *)
(*   - src/Common/AccelerationStructureExecution.h                         *)
(*     (AccelerationStructureExecutionTracker::canUpdateInPlace,           *)
(*     hasForeignConsumers, consumableBy, per-recording ConsumerRecording) *)
(*   - src/D3D12/D3D12AccelerationStructure.cpp                            *)
(*     (buildTopLevelAccelerationStructureFromBuffer,                      *)
(*     updateTopLevelAccelerationStructureFromBuffer,                      *)
(*     updateTopLevelAccelerationStructureInPlaceFromBuffer,               *)
(*     prepareBufferInstances,                                             *)
(*     recordAccelerationStructureInPlaceUpdateBarrier,                    *)
(*     AccelerationStructureStorageLease)                                  *)
(*   - src/Vulkan/VulkanAcceleration.cpp (buildTopLevelFromBuffer,         *)
(*     updateTopLevelFromBuffer, updateTopLevelInPlaceFromBuffer,          *)
(*     prepareBufferInstances, recordInPlaceUpdateBarrier,                 *)
(*     leaseStorageRange, AccelerationStructureKeepAlive::storageLease)    *)
(*   - src/Device.cpp (validateTopLevelInstanceBufferRange,                *)
(*     rejectInsideConditionalExecution)                                   *)
(*                                                                         *)
(* Contract modeled:                                                       *)
(*   - ReserveReferencedBlasStorage (TRUE in the design) keeps a BLAS's    *)
(*     backing storage-range lease active while any referencing TLAS       *)
(*     retains the BLAS after logical destroyAccelerationStructure(blas),  *)
(*     blocking overlapping acceleration-structure creation on that range. *)
(*   - ExcludeForeignConsumers (TRUE in the design) rejects in-place       *)
(*     buffer-driven TLAS updates while another recording holds a consumer *)
(*     lease, and rejects foreign consumers while an in-place update is    *)
(*     active, while admitting reads and subsequent in-place updates on    *)
(*     the same command recording.                                         *)
(*   - EnforcePreUpdateReadBarrier (TRUE in the design) records an         *)
(*     acceleration-structure read-to-write barrier before an in-place     *)
(*     update when the same recording previously read the TLAS.            *)
(*                                                                         *)
(* Trusted boundary / abstracted away:                                     *)
(*   - GPU-authored BLAS device addresses inside raw instance buffers      *)
(*     (caller lifetime obligation) and BVH spatial bounds math.           *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    ReserveReferencedBlasStorage,
    ExcludeForeignConsumers,
    EnforcePreUpdateReadBarrier

ASSUME {ReserveReferencedBlasStorage, ExcludeForeignConsumers,
        EnforcePreUpdateReadBarrier} \subseteq BOOLEAN

Cmds == {1, 2}
MaxVersion == 2
CmdPhases == {"idle", "recording", "inFlight"}
ProducerModes == {"none", "build", "inPlace"}
Outcomes == {"none", "accepted", "rejected"}

VARIABLES
    blasLogical,            \* public BLAS handle liveness
    blasPhysical,           \* native BLAS keepAlive/version liveness
    blasStorageReserved,    \* AccelerationStructureStorageLease active on range
    overlapAsAlive,         \* new AS created on the BLAS storage subrange
    tlasLogical,            \* primary TLAS public handle liveness
    tlasBuilt,              \* primary TLAS has a published version
    tlasPhysical,           \* primary TLAS native backing liveness
    tlasAllowUpdate,        \* primary TLAS built with allowUpdate
    tlasVersion,            \* content generation 0..MaxVersion
    tlasRetainsBlas,        \* primary TLAS version retains BLAS dependency
    outOfPlaceBuilt,        \* distinct destination TLAS built by buffer update
    instBufLogical,         \* GPU instance buffer public handle liveness
    instBufPhysical,        \* GPU instance buffer native storage liveness
    instBufReady,           \* compute pass wrote aligned 64-byte records
    cmdPhase,               \* [Cmds -> CmdPhases]
    cmdConditional,         \* [Cmds -> BOOLEAN] open conditional scope
    cmdConsumerLease,       \* [Cmds -> BOOLEAN] per-recording consumer lease
    cmdProducerMode,        \* [Cmds -> ProducerModes] per-recording producer lease
    cmdReadBeforeInPlace,   \* [Cmds -> BOOLEAN] read followed by in-place update
    cmdPreUpdateBarrier,    \* [Cmds -> BOOLEAN] read->write AS barrier emitted
    cmdRetainsInstBuf,      \* [Cmds -> BOOLEAN] command retains instance buffer
    lastOutcome             \* Outcomes

coreVars == <<
    blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
    tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
    tlasRetainsBlas, outOfPlaceBuilt, instBufLogical, instBufPhysical,
    instBufReady, cmdPhase, cmdConditional, cmdConsumerLease,
    cmdProducerMode, cmdReadBeforeInPlace, cmdPreUpdateBarrier,
    cmdRetainsInstBuf
>>

vars == <<
    blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
    tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
    tlasRetainsBlas, outOfPlaceBuilt, instBufLogical, instBufPhysical,
    instBufReady, cmdPhase, cmdConditional, cmdConsumerLease,
    cmdProducerMode, cmdReadBeforeInPlace, cmdPreUpdateBarrier,
    cmdRetainsInstBuf, lastOutcome
>>

NextTlasPhysical(tLog, tBuilt, cPhase, cCons, cProd) ==
    \/ (tLog /\ tBuilt)
    \/ (\E c \in Cmds : cPhase[c] # "idle" /\ (cCons[c] \/ cProd[c] # "none"))

NextBlasPhysical(bLog, tPhys, tRetBlas) ==
    bLog \/ (tPhys /\ tRetBlas)

NextBlasStorageReserved(bLog, bPhys) ==
    IF ReserveReferencedBlasStorage THEN bPhys ELSE bLog

NextInstBufPhysical(iLog, cPhase, cRetInst) ==
    iLog \/ (\E c \in Cmds : cPhase[c] # "idle" /\ cRetInst[c])

HasForeignProducer(c) ==
    \E other \in Cmds \ {c} :
        cmdPhase[other] # "idle" /\ cmdProducerMode[other] # "none"

HasForeignInPlaceProducer(c) ==
    \E other \in Cmds \ {c} :
        cmdPhase[other] # "idle" /\ cmdProducerMode[other] = "inPlace"

HasForeignConsumer(c) ==
    \E other \in Cmds \ {c} :
        cmdPhase[other] # "idle" /\ cmdConsumerLease[other]

CanConsumeTlas(c) ==
    ExcludeForeignConsumers => ~HasForeignInPlaceProducer(c)

CanUpdateTlasInPlace(c) ==
    /\ ~HasForeignProducer(c)
    /\ (ExcludeForeignConsumers => ~HasForeignConsumer(c))

TypeOK ==
    /\ blasLogical \in BOOLEAN
    /\ blasPhysical \in BOOLEAN
    /\ blasStorageReserved \in BOOLEAN
    /\ overlapAsAlive \in BOOLEAN
    /\ tlasLogical \in BOOLEAN
    /\ tlasBuilt \in BOOLEAN
    /\ tlasPhysical \in BOOLEAN
    /\ tlasAllowUpdate \in BOOLEAN
    /\ tlasVersion \in 0..MaxVersion
    /\ tlasRetainsBlas \in BOOLEAN
    /\ outOfPlaceBuilt \in BOOLEAN
    /\ instBufLogical \in BOOLEAN
    /\ instBufPhysical \in BOOLEAN
    /\ instBufReady \in BOOLEAN
    /\ cmdPhase \in [Cmds -> CmdPhases]
    /\ cmdConditional \in [Cmds -> BOOLEAN]
    /\ cmdConsumerLease \in [Cmds -> BOOLEAN]
    /\ cmdProducerMode \in [Cmds -> ProducerModes]
    /\ cmdReadBeforeInPlace \in [Cmds -> BOOLEAN]
    /\ cmdPreUpdateBarrier \in [Cmds -> BOOLEAN]
    /\ cmdRetainsInstBuf \in [Cmds -> BOOLEAN]
    /\ lastOutcome \in Outcomes

Init ==
    /\ blasLogical = TRUE
    /\ blasPhysical = TRUE
    /\ blasStorageReserved = TRUE
    /\ overlapAsAlive = FALSE
    /\ tlasLogical = TRUE
    /\ tlasBuilt = FALSE
    /\ tlasPhysical = FALSE
    /\ tlasAllowUpdate \in BOOLEAN
    /\ tlasVersion = 0
    /\ tlasRetainsBlas = FALSE
    /\ outOfPlaceBuilt = FALSE
    /\ instBufLogical = TRUE
    /\ instBufPhysical = TRUE
    /\ instBufReady = FALSE
    /\ cmdPhase = [c \in Cmds |-> "idle"]
    /\ cmdConditional = [c \in Cmds |-> FALSE]
    /\ cmdConsumerLease = [c \in Cmds |-> FALSE]
    /\ cmdProducerMode = [c \in Cmds |-> "none"]
    /\ cmdReadBeforeInPlace = [c \in Cmds |-> FALSE]
    /\ cmdPreUpdateBarrier = [c \in Cmds |-> FALSE]
    /\ cmdRetainsInstBuf = [c \in Cmds |-> FALSE]
    /\ lastOutcome = "none"

AcquireCmd(c) ==
    /\ cmdPhase[c] = "idle"
    /\ cmdPhase' = [cmdPhase EXCEPT ![c] = "recording"]
    /\ cmdConditional' = [cmdConditional EXCEPT ![c] = FALSE]
    /\ cmdConsumerLease' = [cmdConsumerLease EXCEPT ![c] = FALSE]
    /\ cmdProducerMode' = [cmdProducerMode EXCEPT ![c] = "none"]
    /\ cmdReadBeforeInPlace' = [cmdReadBeforeInPlace EXCEPT ![c] = FALSE]
    /\ cmdPreUpdateBarrier' = [cmdPreUpdateBarrier EXCEPT ![c] = FALSE]
    /\ cmdRetainsInstBuf' = [cmdRetainsInstBuf EXCEPT ![c] = FALSE]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
        tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
        tlasRetainsBlas, outOfPlaceBuilt, instBufLogical, instBufPhysical,
        instBufReady
       >>

ToggleConditional(c) ==
    /\ cmdPhase[c] = "recording"
    /\ cmdConditional' = [cmdConditional EXCEPT ![c] = ~cmdConditional[c]]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
        tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
        tlasRetainsBlas, outOfPlaceBuilt, instBufLogical, instBufPhysical,
        instBufReady, cmdPhase, cmdConsumerLease, cmdProducerMode,
        cmdReadBeforeInPlace, cmdPreUpdateBarrier, cmdRetainsInstBuf
       >>

WriteInstanceRecordsOnGpu(c) ==
    /\ cmdPhase[c] = "recording"
    /\ instBufLogical
    /\ blasLogical
    /\ instBufReady' = TRUE
    /\ cmdRetainsInstBuf' = [cmdRetainsInstBuf EXCEPT ![c] = TRUE]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
        tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
        tlasRetainsBlas, outOfPlaceBuilt, instBufLogical, instBufPhysical,
        cmdPhase, cmdConditional, cmdConsumerLease, cmdProducerMode,
        cmdReadBeforeInPlace, cmdPreUpdateBarrier
       >>

\* Host-span TLAS build captures explicit BLAS version/keepAlive dependencies.
AttemptBuildTlasSpan(c) ==
    /\ cmdPhase[c] = "recording"
    /\ IF ~cmdConditional[c] /\ tlasLogical /\ ~tlasBuilt /\ blasLogical
          /\ ~HasForeignProducer(c) /\ cmdProducerMode[c] = "none"
          /\ ~HasForeignConsumer(c)
       THEN /\ tlasBuilt' = TRUE
            /\ tlasPhysical' = TRUE
            /\ tlasVersion' = 1
            /\ tlasRetainsBlas' = TRUE
            /\ cmdProducerMode' = [cmdProducerMode EXCEPT ![c] = "build"]
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
                tlasLogical, tlasAllowUpdate, outOfPlaceBuilt, instBufLogical,
                instBufPhysical, instBufReady, cmdPhase, cmdConditional,
                cmdConsumerLease, cmdReadBeforeInPlace, cmdPreUpdateBarrier,
                cmdRetainsInstBuf
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

\* Buffer-driven TLAS build reads GPU-written 64-byte aligned instance records.
AttemptBuildTlasFromBuffer(c, alignedNonEmpty) ==
    /\ cmdPhase[c] = "recording"
    /\ IF ~cmdConditional[c] /\ alignedNonEmpty
          /\ tlasLogical /\ ~tlasBuilt
          /\ instBufLogical /\ instBufReady
          /\ ~HasForeignProducer(c) /\ cmdProducerMode[c] = "none"
          /\ ~HasForeignConsumer(c)
       THEN /\ tlasBuilt' = TRUE
            /\ tlasPhysical' = TRUE
            /\ tlasVersion' = 1
            /\ cmdProducerMode' = [cmdProducerMode EXCEPT ![c] = "build"]
            /\ cmdRetainsInstBuf' = [cmdRetainsInstBuf EXCEPT ![c] = TRUE]
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
                tlasLogical, tlasAllowUpdate, tlasRetainsBlas, outOfPlaceBuilt,
                instBufLogical, instBufPhysical, instBufReady, cmdPhase,
                cmdConditional, cmdConsumerLease, cmdReadBeforeInPlace,
                cmdPreUpdateBarrier
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

AttemptReadTlas(c) ==
    /\ cmdPhase[c] = "recording"
    /\ IF tlasLogical /\ tlasBuilt /\ tlasPhysical /\ CanConsumeTlas(c)
       THEN /\ cmdConsumerLease' = [cmdConsumerLease EXCEPT ![c] = TRUE]
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
                tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate,
                tlasVersion, tlasRetainsBlas, outOfPlaceBuilt, instBufLogical,
                instBufPhysical, instBufReady, cmdPhase, cmdConditional,
                cmdProducerMode, cmdReadBeforeInPlace, cmdPreUpdateBarrier,
                cmdRetainsInstBuf
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

AttemptUpdateTlasFromBufferOutOfPlace(c, alignedNonEmpty, distinctTarget) ==
    /\ cmdPhase[c] = "recording"
    /\ IF ~cmdConditional[c] /\ alignedNonEmpty /\ distinctTarget
          /\ tlasLogical /\ tlasBuilt /\ tlasPhysical /\ tlasAllowUpdate
          /\ ~outOfPlaceBuilt
          /\ instBufLogical /\ instBufReady
          /\ CanConsumeTlas(c)
       THEN /\ outOfPlaceBuilt' = TRUE
            /\ cmdConsumerLease' = [cmdConsumerLease EXCEPT ![c] = TRUE]
            /\ cmdRetainsInstBuf' = [cmdRetainsInstBuf EXCEPT ![c] = TRUE]
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
                tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate,
                tlasVersion, tlasRetainsBlas, instBufLogical, instBufPhysical,
                instBufReady, cmdPhase, cmdConditional, cmdProducerMode,
                cmdReadBeforeInPlace, cmdPreUpdateBarrier
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

AttemptUpdateTlasInPlaceFromBuffer(c, alignedNonEmpty) ==
    /\ cmdPhase[c] = "recording"
    /\ IF ~cmdConditional[c] /\ alignedNonEmpty
          /\ tlasLogical /\ tlasBuilt /\ tlasPhysical /\ tlasAllowUpdate
          /\ tlasVersion < MaxVersion
          /\ instBufLogical /\ instBufReady
          /\ CanUpdateTlasInPlace(c)
       THEN /\ tlasVersion' = tlasVersion + 1
            /\ cmdProducerMode' = [cmdProducerMode EXCEPT ![c] = "inPlace"]
            /\ cmdRetainsInstBuf' = [cmdRetainsInstBuf EXCEPT ![c] = TRUE]
            /\ cmdReadBeforeInPlace' =
                 [cmdReadBeforeInPlace EXCEPT ![c] =
                     (cmdReadBeforeInPlace[c] \/ cmdConsumerLease[c])]
            /\ cmdPreUpdateBarrier' =
                 [cmdPreUpdateBarrier EXCEPT ![c] =
                     IF cmdConsumerLease[c]
                     THEN EnforcePreUpdateReadBarrier
                     ELSE cmdPreUpdateBarrier[c]]
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
                tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate,
                tlasRetainsBlas, outOfPlaceBuilt, instBufLogical,
                instBufPhysical, instBufReady, cmdPhase, cmdConditional,
                cmdConsumerLease
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

AttemptCreateOverlappingAs ==
    /\ ~overlapAsAlive
    /\ IF ~blasStorageReserved
       THEN /\ overlapAsAlive' = TRUE
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                blasLogical, blasPhysical, blasStorageReserved, tlasLogical,
                tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
                tlasRetainsBlas, outOfPlaceBuilt, instBufLogical,
                instBufPhysical, instBufReady, cmdPhase, cmdConditional,
                cmdConsumerLease, cmdProducerMode, cmdReadBeforeInPlace,
                cmdPreUpdateBarrier, cmdRetainsInstBuf
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

SubmitCmd(c) ==
    /\ cmdPhase[c] = "recording"
    /\ ~cmdConditional[c]
    /\ cmdPhase' = [cmdPhase EXCEPT ![c] = "inFlight"]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
        tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
        tlasRetainsBlas, outOfPlaceBuilt, instBufLogical, instBufPhysical,
        instBufReady, cmdConditional, cmdConsumerLease, cmdProducerMode,
        cmdReadBeforeInPlace, cmdPreUpdateBarrier, cmdRetainsInstBuf
       >>

CompleteCmd(c) ==
    /\ cmdPhase[c] = "inFlight"
    /\ LET nextPhase == [cmdPhase EXCEPT ![c] = "idle"]
           nextCons == [cmdConsumerLease EXCEPT ![c] = FALSE]
           nextProd == [cmdProducerMode EXCEPT ![c] = "none"]
           nextRetInst == [cmdRetainsInstBuf EXCEPT ![c] = FALSE]
           nextTlasPhys ==
               NextTlasPhysical(tlasLogical, tlasBuilt, nextPhase,
                                nextCons, nextProd)
           nextRetBlas == tlasRetainsBlas /\ nextTlasPhys
           nextBlasPhys == NextBlasPhysical(blasLogical, nextTlasPhys, nextRetBlas)
           nextReserved == NextBlasStorageReserved(blasLogical, nextBlasPhys)
           nextInstPhys == NextInstBufPhysical(instBufLogical, nextPhase, nextRetInst)
       IN /\ cmdPhase' = nextPhase
          /\ cmdConsumerLease' = nextCons
          /\ cmdProducerMode' = nextProd
          /\ cmdReadBeforeInPlace' = [cmdReadBeforeInPlace EXCEPT ![c] = FALSE]
          /\ cmdPreUpdateBarrier' = [cmdPreUpdateBarrier EXCEPT ![c] = FALSE]
          /\ cmdRetainsInstBuf' = nextRetInst
          /\ tlasPhysical' = nextTlasPhys
          /\ tlasRetainsBlas' = nextRetBlas
          /\ blasPhysical' = nextBlasPhys
          /\ blasStorageReserved' = nextReserved
          /\ instBufPhysical' = nextInstPhys
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              blasLogical, overlapAsAlive, tlasLogical, tlasBuilt,
              tlasAllowUpdate, tlasVersion, outOfPlaceBuilt, instBufLogical,
              instBufReady, cmdConditional
             >>

AbandonCmd(c) ==
    /\ cmdPhase[c] = "recording"
    /\ LET rolledBackFirstBuild == cmdProducerMode[c] = "build"
           nextPhase == [cmdPhase EXCEPT ![c] = "idle"]
           nextCons == [cmdConsumerLease EXCEPT ![c] = FALSE]
           nextProd == [cmdProducerMode EXCEPT ![c] = "none"]
           nextRetInst == [cmdRetainsInstBuf EXCEPT ![c] = FALSE]
           nextTlasBuilt == IF rolledBackFirstBuild THEN FALSE ELSE tlasBuilt
           nextTlasPhys ==
               NextTlasPhysical(tlasLogical, nextTlasBuilt, nextPhase,
                                nextCons, nextProd)
           nextRetBlas == tlasRetainsBlas /\ nextTlasPhys
           nextTlasVer == IF ~nextTlasBuilt /\ ~nextTlasPhys THEN 0 ELSE tlasVersion
           nextBlasPhys == NextBlasPhysical(blasLogical, nextTlasPhys, nextRetBlas)
           nextReserved == NextBlasStorageReserved(blasLogical, nextBlasPhys)
           nextInstPhys == NextInstBufPhysical(instBufLogical, nextPhase, nextRetInst)
       IN /\ cmdPhase' = nextPhase
          /\ cmdConditional' = [cmdConditional EXCEPT ![c] = FALSE]
          /\ cmdConsumerLease' = nextCons
          /\ cmdProducerMode' = nextProd
          /\ cmdReadBeforeInPlace' = [cmdReadBeforeInPlace EXCEPT ![c] = FALSE]
          /\ cmdPreUpdateBarrier' = [cmdPreUpdateBarrier EXCEPT ![c] = FALSE]
          /\ cmdRetainsInstBuf' = nextRetInst
          /\ tlasBuilt' = nextTlasBuilt
          /\ tlasPhysical' = nextTlasPhys
          /\ tlasVersion' = nextTlasVer
          /\ tlasRetainsBlas' = nextRetBlas
          /\ blasPhysical' = nextBlasPhys
          /\ blasStorageReserved' = nextReserved
          /\ instBufPhysical' = nextInstPhys
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              blasLogical, overlapAsAlive, tlasLogical, tlasAllowUpdate,
              outOfPlaceBuilt, instBufLogical, instBufReady
             >>

DestroyBlas ==
    /\ blasLogical
    /\ LET nextBlasPhys == NextBlasPhysical(FALSE, tlasPhysical, tlasRetainsBlas)
           nextReserved == NextBlasStorageReserved(FALSE, nextBlasPhys)
       IN /\ blasLogical' = FALSE
          /\ blasPhysical' = nextBlasPhys
          /\ blasStorageReserved' = nextReserved
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              overlapAsAlive, tlasLogical, tlasBuilt, tlasPhysical,
              tlasAllowUpdate, tlasVersion, tlasRetainsBlas, outOfPlaceBuilt,
              instBufLogical, instBufPhysical, instBufReady, cmdPhase,
              cmdConditional, cmdConsumerLease, cmdProducerMode,
              cmdReadBeforeInPlace, cmdPreUpdateBarrier, cmdRetainsInstBuf
             >>

DestroyTlas ==
    /\ tlasLogical
    /\ LET nextTlasPhys ==
               NextTlasPhysical(FALSE, FALSE, cmdPhase,
                                cmdConsumerLease, cmdProducerMode)
           nextRetBlas == tlasRetainsBlas /\ nextTlasPhys
           nextBlasPhys == NextBlasPhysical(blasLogical, nextTlasPhys, nextRetBlas)
           nextReserved == NextBlasStorageReserved(blasLogical, nextBlasPhys)
       IN /\ tlasLogical' = FALSE
          /\ tlasBuilt' = FALSE
          /\ tlasPhysical' = nextTlasPhys
          /\ tlasRetainsBlas' = nextRetBlas
          /\ blasPhysical' = nextBlasPhys
          /\ blasStorageReserved' = nextReserved
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              blasLogical, overlapAsAlive, tlasAllowUpdate, tlasVersion,
              outOfPlaceBuilt, instBufLogical, instBufPhysical, instBufReady,
              cmdPhase, cmdConditional, cmdConsumerLease, cmdProducerMode,
              cmdReadBeforeInPlace, cmdPreUpdateBarrier, cmdRetainsInstBuf
             >>

DestroyInstBuf ==
    /\ instBufLogical
    /\ instBufLogical' = FALSE
    /\ instBufPhysical' = NextInstBufPhysical(FALSE, cmdPhase, cmdRetainsInstBuf)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        blasLogical, blasPhysical, blasStorageReserved, overlapAsAlive,
        tlasLogical, tlasBuilt, tlasPhysical, tlasAllowUpdate, tlasVersion,
        tlasRetainsBlas, outOfPlaceBuilt, instBufReady, cmdPhase,
        cmdConditional, cmdConsumerLease, cmdProducerMode,
        cmdReadBeforeInPlace, cmdPreUpdateBarrier, cmdRetainsInstBuf
       >>

Next ==
    \/ \E c \in Cmds :
         \/ AcquireCmd(c)
         \/ ToggleConditional(c)
         \/ WriteInstanceRecordsOnGpu(c)
         \/ AttemptBuildTlasSpan(c)
         \/ \E ok \in BOOLEAN :
              \/ AttemptBuildTlasFromBuffer(c, ok)
              \/ AttemptUpdateTlasInPlaceFromBuffer(c, ok)
              \/ \E dist \in BOOLEAN :
                   AttemptUpdateTlasFromBufferOutOfPlace(c, ok, dist)
         \/ AttemptReadTlas(c)
         \/ SubmitCmd(c)
         \/ CompleteCmd(c)
         \/ AbandonCmd(c)
    \/ AttemptCreateOverlappingAs
    \/ DestroyBlas
    \/ DestroyTlas
    \/ DestroyInstBuf

Spec == Init /\ [][Next]_vars

\* BLAS backing storage never aliases a newly created overlapping AS while the
\* BLAS remains physically alive (including via a referencing live TLAS).
ReferencedBlasStorageStaysReserved ==
    /\ ~(blasPhysical /\ overlapAsAlive)
    /\ (tlasPhysical /\ tlasRetainsBlas => blasPhysical)

\* An active in-place TLAS update is strictly isolated from foreign consumers
\* and foreign producers, while allowing same-recording reads and updates.
ForeignConsumersIsolatedFromInPlaceUpdate ==
    \A c1, c2 \in Cmds :
        (c1 # c2 /\ cmdPhase[c1] # "idle" /\ cmdProducerMode[c1] = "inPlace") =>
            ~(cmdPhase[c2] # "idle"
              /\ (cmdConsumerLease[c2] \/ cmdProducerMode[c2] # "none"))

\* An in-place TLAS update recorded after an earlier read in the same command
\* buffer always records the read-before-write acceleration-structure barrier.
SameCommandReadOrderedBeforeInPlaceUpdate ==
    \A c \in Cmds :
        (cmdPhase[c] # "idle" /\ cmdReadBeforeInPlace[c]) =>
            cmdPreUpdateBarrier[c]

BufferBuildRetainsInstanceBuffer ==
    /\ instBufPhysical <=>
        NextInstBufPhysical(instBufLogical, cmdPhase, cmdRetainsInstBuf)
    /\ tlasPhysical <=>
        NextTlasPhysical(tlasLogical, tlasBuilt, cmdPhase,
                         cmdConsumerLease, cmdProducerMode)
    /\ (~tlasAllowUpdate => tlasVersion <= 1 /\ ~outOfPlaceBuilt)
    /\ (\A c \in Cmds : cmdPhase[c] = "inFlight" => ~cmdConditional[c])

Safety ==
    /\ ReferencedBlasStorageStaysReserved
    /\ ForeignConsumersIsolatedFromInPlaceUpdate
    /\ SameCommandReadOrderedBeforeInPlaceUpdate
    /\ BufferBuildRetainsInstanceBuffer

StepSafety ==
    [][/\ (lastOutcome' = "rejected" => coreVars' = coreVars)
       /\ (tlasVersion' > tlasVersion =>
             \E c \in Cmds : cmdPhase[c] = "recording" /\ ~cmdConditional[c])
       /\ (outOfPlaceBuilt' # outOfPlaceBuilt =>
             \E c \in Cmds : cmdPhase[c] = "recording" /\ ~cmdConditional[c])
       /\ (\A c \in Cmds :
             (cmdConditional[c] /\ cmdPhase'[c] = "recording") =>
               cmdProducerMode'[c] = cmdProducerMode[c])]_vars
=============================================================================
