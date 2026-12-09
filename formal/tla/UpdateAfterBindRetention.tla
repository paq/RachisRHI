----------------------- MODULE UpdateAfterBindRetention -----------------------
(***************************************************************************)
(* Update-after-bind in-place slot replacement, pre-write command element  *)
(* retention across recording and GPU execution, manual-residency          *)
(* gathering under submission publication locks, logical binding-pool      *)
(* destruction gating, and atomic rollback on mid-bind failure.            *)
(*                                                                         *)
(* Native correspondence:                                                  *)
(*   - src/Common/InPlaceBindingRetention.h                                *)
(*     (InPlaceBindingRetention::reserve, record, visitSince)              *)
(*   - src/D3D12/D3D12Binding.cpp (prepareInPlaceWrites,                   *)
(*     stageInPlaceRetention, commitInPlaceWrites, publishInPlaceWrites),  *)
(*     src/D3D12/D3D12Residency.h (InPlaceDescriptorEpoch,                 *)
(*     InPlaceDescriptorPublication), src/D3D12/D3D12CommandRecording.cpp  *)
(*     (prepareBindingSetBatch, retainBindingSetBatchDependencies),        *)
(*     src/D3D12/D3D12Queue.cpp (PublicationSubmissionLock,                *)
(*     acquireInPlaceResidencies, retainsInPlaceEpochs)                    *)
(*   - src/Vulkan/VulkanBindings.cpp (stageSlots, publishInPlaceUpdate     *)
(*     chaining superseded slots and next versions, pool logicalAlive      *)
(*     gate), src/Vulkan/VulkanGraphics.cpp (bindDescriptorSetBatch)       *)
(*   - src/Metal/MetalBindings.mm (retainMetalBindingSetElements,          *)
(*     MetalArgumentEra, metalWriteElementsInPlace),                       *)
(*     src/Metal/MetalEncoding.mm (metalRetainBoundBindingSets rollback)   *)
(*                                                                         *)
(* Contract modeled:                                                       *)
(*   - An update-after-bind binding set mutates its descriptor slot in     *)
(*     place without allocating a replacement pool version.                *)
(*   - RetainReplacedElements (TRUE in the design) retains both replaced   *)
(*     and newly written slot elements for every active command buffer     *)
(*     that bound the set before the write until that command retires.     *)
(*   - RequireLivePoolOnUpdate (TRUE in the design) rejects in-place       *)
(*     updates once the owning binding pool is logically destroyed, while  *)
(*     existing bound commands continue executing safely.                  *)
(*   - RollbackFailedBind (TRUE in the design) rolls back tentative        *)
(*     element retention when a subsequent step of binding fails.          *)
(*   - HoldSubmitPublicationLock (TRUE in the design) holds the set's      *)
(*     publication lock from submit-time residency gathering through       *)
(*     native command-queue execution so an evicted resource cannot be     *)
(*     written into the live table mid-submission.                         *)
(*                                                                         *)
(* Trusted boundary / abstracted away:                                     *)
(*   - GPU shader indexing across multiple array slots and unretained      *)
(*     command pools (caller lifetime obligation).                         *)
(***************************************************************************)
EXTENDS Integers

CONSTANTS
    RetainReplacedElements,
    RequireLivePoolOnUpdate,
    RollbackFailedBind,
    HoldSubmitPublicationLock

ASSUME {RetainReplacedElements, RequireLivePoolOnUpdate,
        RollbackFailedBind, HoldSubmitPublicationLock} \subseteq BOOLEAN

Resources == {1, 2}
OptionalResources == {0, 1, 2}
Commands == {0, 1}
NoCommand == -1
OptionalCommands == Commands \cup {NoCommand}
CmdPhases == {"idle", "recording", "submitting", "inFlight"}
Outcomes == {"none", "accepted", "rejected"}

VARIABLES
    poolLogical,                    \* public BindingPoolHandle liveness
    poolPhysical,                   \* native descriptor pool liveness
    setLogical,                     \* public BindingSetHandle liveness
    setPhysical,                    \* native descriptor table liveness
    slotResource,                   \* resource currently published in slot
    resLogical,                     \* [Resources -> BOOLEAN] handle liveness
    resPhysical,                    \* [Resources -> BOOLEAN] storage liveness
    resResident,                    \* [Resources -> BOOLEAN] manual residency
    cmdPhase,                       \* [Commands -> CmdPhases]
    cmdBound,                       \* [Commands -> BOOLEAN]
    cmdRetainedElements,            \* [Commands -> SUBSET Resources]
    cmdObservedElements,            \* [Commands -> SUBSET Resources]
    cmdResidencyLeases,             \* [Commands -> SUBSET Resources]
    cmdCommittedSlot,               \* [Commands -> OptionalResources]
    publicationLockHolder,          \* OptionalCommands
    inPlaceUpdateAfterPoolDestroy,  \* TRUE if update accepted after pool destroy
    lastBindFailedCleanly,          \* FALSE if rejected bind leaked retainers
    lastOutcome                     \* Outcomes

coreVars == <<
    poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
    resLogical, resPhysical, resResident, cmdPhase, cmdBound,
    cmdRetainedElements, cmdObservedElements, cmdResidencyLeases,
    cmdCommittedSlot, publicationLockHolder,
    inPlaceUpdateAfterPoolDestroy, lastBindFailedCleanly
>>

vars == <<
    poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
    resLogical, resPhysical, resResident, cmdPhase, cmdBound,
    cmdRetainedElements, cmdObservedElements, cmdResidencyLeases,
    cmdCommittedSlot, publicationLockHolder,
    inPlaceUpdateAfterPoolDestroy, lastBindFailedCleanly, lastOutcome
>>

AnyBoundCommand(cPhase, cBound) ==
    \E c \in Commands : cPhase[c] # "idle" /\ cBound[c]

NextSetPhysical(sLog, cPhase, cBound) ==
    sLog \/ AnyBoundCommand(cPhase, cBound)

NextPoolPhysical(pLog, sPhys) ==
    pLog \/ sPhys

NextResPhysical(rLog, sPhys, slotR, cPhase, cRet) ==
    [r \in Resources |->
        \/ rLog[r]
        \/ (sPhys /\ slotR = r)
        \/ (\E c \in Commands : cPhase[c] # "idle" /\ r \in cRet[c])]

TypeOK ==
    /\ poolLogical \in BOOLEAN
    /\ poolPhysical \in BOOLEAN
    /\ setLogical \in BOOLEAN
    /\ setPhysical \in BOOLEAN
    /\ slotResource \in Resources
    /\ resLogical \in [Resources -> BOOLEAN]
    /\ resPhysical \in [Resources -> BOOLEAN]
    /\ resResident \in [Resources -> BOOLEAN]
    /\ cmdPhase \in [Commands -> CmdPhases]
    /\ cmdBound \in [Commands -> BOOLEAN]
    /\ cmdRetainedElements \in [Commands -> SUBSET Resources]
    /\ cmdObservedElements \in [Commands -> SUBSET Resources]
    /\ cmdResidencyLeases \in [Commands -> SUBSET Resources]
    /\ cmdCommittedSlot \in [Commands -> OptionalResources]
    /\ publicationLockHolder \in OptionalCommands
    /\ inPlaceUpdateAfterPoolDestroy \in BOOLEAN
    /\ lastBindFailedCleanly \in BOOLEAN
    /\ lastOutcome \in Outcomes

Init ==
    /\ poolLogical = TRUE
    /\ poolPhysical = TRUE
    /\ setLogical = TRUE
    /\ setPhysical = TRUE
    /\ slotResource = 1
    /\ resLogical = [r \in Resources |-> TRUE]
    /\ resPhysical = [r \in Resources |-> TRUE]
    /\ resResident = [r \in Resources |-> TRUE]
    /\ cmdPhase = [c \in Commands |-> "idle"]
    /\ cmdBound = [c \in Commands |-> FALSE]
    /\ cmdRetainedElements = [c \in Commands |-> {}]
    /\ cmdObservedElements = [c \in Commands |-> {}]
    /\ cmdResidencyLeases = [c \in Commands |-> {}]
    /\ cmdCommittedSlot = [c \in Commands |-> 0]
    /\ publicationLockHolder = NoCommand
    /\ inPlaceUpdateAfterPoolDestroy = FALSE
    /\ lastBindFailedCleanly = TRUE
    /\ lastOutcome = "none"

AcquireCommand(c) ==
    /\ cmdPhase[c] = "idle"
    /\ cmdPhase' = [cmdPhase EXCEPT ![c] = "recording"]
    /\ cmdBound' = [cmdBound EXCEPT ![c] = FALSE]
    /\ cmdRetainedElements' = [cmdRetainedElements EXCEPT ![c] = {}]
    /\ cmdObservedElements' = [cmdObservedElements EXCEPT ![c] = {}]
    /\ cmdResidencyLeases' = [cmdResidencyLeases EXCEPT ![c] = {}]
    /\ cmdCommittedSlot' = [cmdCommittedSlot EXCEPT ![c] = 0]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
        resLogical, resPhysical, resResident, publicationLockHolder,
        inPlaceUpdateAfterPoolDestroy, lastBindFailedCleanly
       >>

AttemptBind(c, midBindFail) ==
    /\ cmdPhase[c] = "recording"
    /\ ~cmdBound[c]
    /\ IF ~setLogical
       THEN /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars
       ELSE IF midBindFail
            THEN IF RollbackFailedBind
                 THEN /\ lastOutcome' = "rejected"
                      /\ UNCHANGED coreVars
                 ELSE LET leakedRet ==
                              [cmdRetainedElements EXCEPT ![c] = {slotResource}]
                      IN /\ cmdRetainedElements' = leakedRet
                         /\ resPhysical' =
                              NextResPhysical(resLogical, setPhysical,
                                              slotResource, cmdPhase, leakedRet)
                         /\ lastBindFailedCleanly' = FALSE
                         /\ lastOutcome' = "rejected"
                         /\ UNCHANGED <<
                             poolLogical, poolPhysical, setLogical, setPhysical,
                             slotResource, resLogical, resResident, cmdPhase,
                             cmdBound, cmdObservedElements, cmdResidencyLeases,
                             cmdCommittedSlot, publicationLockHolder,
                             inPlaceUpdateAfterPoolDestroy
                            >>
            ELSE LET nextBound == [cmdBound EXCEPT ![c] = TRUE]
                     nextRet ==
                         [cmdRetainedElements EXCEPT ![c] =
                             IF RetainReplacedElements THEN {slotResource} ELSE {}]
                     nextObs == [cmdObservedElements EXCEPT ![c] = {slotResource}]
                 IN /\ cmdBound' = nextBound
                    /\ cmdRetainedElements' = nextRet
                    /\ cmdObservedElements' = nextObs
                    /\ lastOutcome' = "accepted"
                    /\ UNCHANGED <<
                        poolLogical, poolPhysical, setLogical, setPhysical,
                        slotResource, resLogical, resPhysical, resResident,
                        cmdPhase, cmdResidencyLeases, cmdCommittedSlot,
                        publicationLockHolder, inPlaceUpdateAfterPoolDestroy,
                        lastBindFailedCleanly
                       >>

AttemptInPlaceUpdate(newRes) ==
    LET valid ==
            /\ setLogical
            /\ resLogical[newRes]
            /\ (RequireLivePoolOnUpdate => poolLogical)
            /\ publicationLockHolder = NoCommand
    IN IF valid
       THEN LET nextObs ==
                    [c \in Commands |->
                        IF cmdPhase[c] # "idle" /\ cmdBound[c]
                        THEN cmdObservedElements[c] \cup {slotResource, newRes}
                        ELSE cmdObservedElements[c]]
                nextRet ==
                    [c \in Commands |->
                        IF cmdPhase[c] # "idle" /\ cmdBound[c] /\ RetainReplacedElements
                        THEN cmdRetainedElements[c] \cup {slotResource, newRes}
                        ELSE cmdRetainedElements[c]]
                nextResPhys ==
                    NextResPhysical(resLogical, setPhysical, newRes, cmdPhase, nextRet)
            IN /\ slotResource' = newRes
               /\ cmdObservedElements' = nextObs
               /\ cmdRetainedElements' = nextRet
               /\ resPhysical' = nextResPhys
               /\ inPlaceUpdateAfterPoolDestroy' =
                    (inPlaceUpdateAfterPoolDestroy \/ ~poolLogical)
               /\ lastOutcome' = "accepted"
               /\ UNCHANGED <<
                   poolLogical, poolPhysical, setLogical, setPhysical,
                   resLogical, resResident, cmdPhase, cmdBound,
                   cmdResidencyLeases, cmdCommittedSlot, publicationLockHolder,
                   lastBindFailedCleanly
                  >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

BeginSubmit(c) ==
    /\ cmdPhase[c] = "recording"
    /\ publicationLockHolder = NoCommand
    /\ \A other \in Commands : cmdPhase[other] # "submitting"
    /\ IF cmdBound[c] /\ ~resResident[slotResource]
       THEN /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars
       ELSE /\ cmdPhase' = [cmdPhase EXCEPT ![c] = "submitting"]
            /\ cmdResidencyLeases' =
                 [cmdResidencyLeases EXCEPT ![c] =
                     IF cmdBound[c] THEN {slotResource} ELSE {}]
            /\ publicationLockHolder' =
                 IF cmdBound[c] /\ HoldSubmitPublicationLock THEN c ELSE NoCommand
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                poolLogical, poolPhysical, setLogical, setPhysical,
                slotResource, resLogical, resPhysical, resResident,
                cmdBound, cmdRetainedElements, cmdObservedElements,
                cmdCommittedSlot, inPlaceUpdateAfterPoolDestroy,
                lastBindFailedCleanly
               >>

FinishSubmit(c) ==
    /\ cmdPhase[c] = "submitting"
    /\ cmdPhase' = [cmdPhase EXCEPT ![c] = "inFlight"]
    /\ cmdCommittedSlot' =
         [cmdCommittedSlot EXCEPT ![c] = IF cmdBound[c] THEN slotResource ELSE 0]
    /\ cmdObservedElements' =
         [cmdObservedElements EXCEPT ![c] =
             IF cmdBound[c]
             THEN cmdObservedElements[c] \cup {slotResource}
             ELSE cmdObservedElements[c]]
    /\ publicationLockHolder' = NoCommand
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
        resLogical, resPhysical, resResident, cmdBound, cmdRetainedElements,
        cmdResidencyLeases, inPlaceUpdateAfterPoolDestroy,
        lastBindFailedCleanly
       >>

AbortSubmit(c) ==
    /\ cmdPhase[c] = "submitting"
    /\ LET nextPhase == [cmdPhase EXCEPT ![c] = "idle"]
           nextBound == [cmdBound EXCEPT ![c] = FALSE]
           nextRet == [cmdRetainedElements EXCEPT ![c] = {}]
           nextSetPhys == NextSetPhysical(setLogical, nextPhase, nextBound)
           nextPoolPhys == NextPoolPhysical(poolLogical, nextSetPhys)
           nextResPhys ==
               NextResPhysical(resLogical, nextSetPhys, slotResource,
                               nextPhase, nextRet)
       IN /\ cmdPhase' = nextPhase
          /\ cmdBound' = nextBound
          /\ cmdRetainedElements' = nextRet
          /\ cmdObservedElements' = [cmdObservedElements EXCEPT ![c] = {}]
          /\ cmdResidencyLeases' = [cmdResidencyLeases EXCEPT ![c] = {}]
          /\ cmdCommittedSlot' = [cmdCommittedSlot EXCEPT ![c] = 0]
          /\ publicationLockHolder' = NoCommand
          /\ setPhysical' = nextSetPhys
          /\ poolPhysical' = nextPoolPhys
          /\ resPhysical' = nextResPhys
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              poolLogical, setLogical, slotResource, resLogical, resResident,
              inPlaceUpdateAfterPoolDestroy, lastBindFailedCleanly
             >>

RetireCommand(c) ==
    /\ cmdPhase[c] \in {"recording", "inFlight"}
    /\ LET nextPhase == [cmdPhase EXCEPT ![c] = "idle"]
           nextBound == [cmdBound EXCEPT ![c] = FALSE]
           nextRet == [cmdRetainedElements EXCEPT ![c] = {}]
           nextSetPhys == NextSetPhysical(setLogical, nextPhase, nextBound)
           nextPoolPhys == NextPoolPhysical(poolLogical, nextSetPhys)
           nextResPhys ==
               NextResPhysical(resLogical, nextSetPhys, slotResource,
                               nextPhase, nextRet)
       IN /\ cmdPhase' = nextPhase
          /\ cmdBound' = nextBound
          /\ cmdRetainedElements' = nextRet
          /\ cmdObservedElements' = [cmdObservedElements EXCEPT ![c] = {}]
          /\ cmdResidencyLeases' = [cmdResidencyLeases EXCEPT ![c] = {}]
          /\ cmdCommittedSlot' = [cmdCommittedSlot EXCEPT ![c] = 0]
          /\ setPhysical' = nextSetPhys
          /\ poolPhysical' = nextPoolPhys
          /\ resPhysical' = nextResPhys
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              poolLogical, setLogical, slotResource, resLogical, resResident,
              publicationLockHolder, inPlaceUpdateAfterPoolDestroy,
              lastBindFailedCleanly
             >>

Evict(r) ==
    /\ resLogical[r]
    /\ resResident[r]
    /\ \A c \in Commands : r \notin cmdResidencyLeases[c]
    /\ resResident' = [resResident EXCEPT ![r] = FALSE]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
        resLogical, resPhysical, cmdPhase, cmdBound, cmdRetainedElements,
        cmdObservedElements, cmdResidencyLeases, cmdCommittedSlot,
        publicationLockHolder, inPlaceUpdateAfterPoolDestroy,
        lastBindFailedCleanly
       >>

MakeResident(r) ==
    /\ resLogical[r]
    /\ ~resResident[r]
    /\ resResident' = [resResident EXCEPT ![r] = TRUE]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
        resLogical, resPhysical, cmdPhase, cmdBound, cmdRetainedElements,
        cmdObservedElements, cmdResidencyLeases, cmdCommittedSlot,
        publicationLockHolder, inPlaceUpdateAfterPoolDestroy,
        lastBindFailedCleanly
       >>

DestroyPool ==
    /\ poolLogical
    /\ poolLogical' = FALSE
    /\ poolPhysical' = NextPoolPhysical(FALSE, setPhysical)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        setLogical, setPhysical, slotResource, resLogical, resPhysical,
        resResident, cmdPhase, cmdBound, cmdRetainedElements,
        cmdObservedElements, cmdResidencyLeases, cmdCommittedSlot,
        publicationLockHolder, inPlaceUpdateAfterPoolDestroy,
        lastBindFailedCleanly
       >>

DestroySet ==
    /\ setLogical
    /\ LET nextSetPhys == NextSetPhysical(FALSE, cmdPhase, cmdBound)
           nextPoolPhys == NextPoolPhysical(poolLogical, nextSetPhys)
           nextResPhys ==
               NextResPhysical(resLogical, nextSetPhys, slotResource,
                               cmdPhase, cmdRetainedElements)
       IN /\ setLogical' = FALSE
          /\ setPhysical' = nextSetPhys
          /\ poolPhysical' = nextPoolPhys
          /\ resPhysical' = nextResPhys
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              poolLogical, slotResource, resLogical, resResident, cmdPhase,
              cmdBound, cmdRetainedElements, cmdObservedElements,
              cmdResidencyLeases, cmdCommittedSlot, publicationLockHolder,
              inPlaceUpdateAfterPoolDestroy, lastBindFailedCleanly
             >>

DestroyResource(r) ==
    /\ resLogical[r]
    /\ LET nextRLog == [resLogical EXCEPT ![r] = FALSE]
           nextResPhys ==
               NextResPhysical(nextRLog, setPhysical, slotResource,
                               cmdPhase, cmdRetainedElements)
       IN /\ resLogical' = nextRLog
          /\ resPhysical' = nextResPhys
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              poolLogical, poolPhysical, setLogical, setPhysical, slotResource,
              resResident, cmdPhase, cmdBound, cmdRetainedElements,
              cmdObservedElements, cmdResidencyLeases, cmdCommittedSlot,
              publicationLockHolder, inPlaceUpdateAfterPoolDestroy,
              lastBindFailedCleanly
             >>

Next ==
    \/ \E c \in Commands :
         \/ AcquireCommand(c)
         \/ \E fail \in BOOLEAN : AttemptBind(c, fail)
         \/ BeginSubmit(c)
         \/ FinishSubmit(c)
         \/ AbortSubmit(c)
         \/ RetireCommand(c)
    \/ \E r \in Resources :
         \/ AttemptInPlaceUpdate(r)
         \/ Evict(r)
         \/ MakeResident(r)
         \/ DestroyResource(r)
    \/ DestroyPool
    \/ DestroySet

Spec == Init /\ [][Next]_vars

\* Every command that bound the set retains physical backing for the pool, set,
\* and every element it could observe across later in-place slot replacements.
BoundCommandsRetainObservedElements ==
    \A c \in Commands :
        (cmdPhase[c] # "idle" /\ cmdBound[c]) =>
            /\ setPhysical
            /\ poolPhysical
            /\ \A r \in cmdObservedElements[c] : resPhysical[r]

\* In-place updates never succeed once the binding pool has been destroyed.
NoInPlaceWriteAfterPoolDestroy ==
    ~inPlaceUpdateAfterPoolDestroy

\* Failed binds roll back tentative element retention cleanly.
FailedBindRestoresCommandState ==
    /\ lastBindFailedCleanly
    /\ \A c \in Commands :
        ~cmdBound[c] =>
            /\ cmdRetainedElements[c] = {}
            /\ cmdObservedElements[c] = {}
            /\ cmdResidencyLeases[c] = {}

\* Every in-flight bound command leased and keeps resident the exact slot
\* resource published when native command execution committed.
InFlightElementsStayResident ==
    \A c \in Commands :
        (cmdPhase[c] = "inFlight" /\ cmdBound[c]) =>
            /\ cmdCommittedSlot[c] \in cmdResidencyLeases[c]
            /\ resResident[cmdCommittedSlot[c]]

ExactPhysicalLifetimes ==
    /\ setPhysical <=> NextSetPhysical(setLogical, cmdPhase, cmdBound)
    /\ poolPhysical <=> NextPoolPhysical(poolLogical, setPhysical)
    /\ resPhysical =
        NextResPhysical(resLogical, setPhysical, slotResource,
                        cmdPhase, cmdRetainedElements)
    /\ ((\A c \in Commands : cmdPhase[c] # "submitting") =>
            publicationLockHolder = NoCommand)

Safety ==
    /\ BoundCommandsRetainObservedElements
    /\ NoInPlaceWriteAfterPoolDestroy
    /\ FailedBindRestoresCommandState
    /\ InFlightElementsStayResident
    /\ ExactPhysicalLifetimes

StepSafety ==
    [][/\ (RollbackFailedBind /\ lastOutcome' = "rejected") => coreVars' = coreVars
       /\ (RequireLivePoolOnUpdate /\ ~poolLogical) => slotResource' = slotResource
       /\ (HoldSubmitPublicationLock /\ publicationLockHolder # NoCommand) =>
             slotResource' = slotResource]_vars
=============================================================================
