----------------------- MODULE FillAndClearPublication -----------------------
(***************************************************************************)
(* Transactional multi-chunk buffer fill and storage-texture clear         *)
(* preparation, layout-tracking rollback on rejection, queue and           *)
(* rendering/conditional-execution scope enforcement, and physical         *)
(* resource retention.                                                     *)
(*                                                                         *)
(* Native correspondence:                                                  *)
(*   - src/Internal/FillAndClearValidation.h                               *)
(*     (validateBufferFillRequest, resolveBufferFillRange,                 *)
(*     validateStorageTextureClear)                                        *)
(*   - src/D3D12/D3D12FillAndClear.cpp (ResourceManager::fillBuffer,       *)
(*     ResourceManager::clearStorageTexture,                               *)
(*     LegacyTextureStateInsertionGuard, prepareTextureLayoutUse,          *)
(*     commitTextureLayoutUse)                                             *)
(*   - src/Metal/MetalFillAndClear.mm (MetalDevice::fillBuffer,            *)
(*     MetalDevice::clearStorageTexture, metalCheckLayoutTransitions,      *)
(*     metalPrepareLayoutTransitions, metalCommitLayoutTransitions)        *)
(*   - src/Vulkan/VulkanCopies.cpp (VulkanResourceAllocator::fillBuffer,   *)
(*     VulkanResourceAllocator::clearStorageTexture,                       *)
(*     markCommandLayoutsLocked, rollBackCommandLayoutsLocked)             *)
(*   - src/Device.cpp (Device::fillBuffer, Device::clearStorageTexture,    *)
(*     requireComputeCapableOutsideRendering,                              *)
(*     rejectInsideConditionalExecution)                                   *)
(*                                                                         *)
(* Contract modeled:                                                       *)
(*   - fillBuffer and clearStorageTexture accept only graphics or compute  *)
(*     command buffers outside rendering and (when                         *)
(*     RejectInsideConditionalScope = TRUE) outside conditional execution. *)
(*   - StageAllChunksBeforeEncode (TRUE in the design) prepares all        *)
(*     descriptors/constant slices and dependency retentions across every  *)
(*     chunk before encoding, so mid-preparation failure on chunk 1 leaves *)
(*     zero partial chunks encoded.                                        *)
(*   - CommitLayoutOnlyOnAccept (TRUE in the design) commits or rolls back *)
(*     staged unorderedAccess layout requirements so a rejected            *)
(*     clearStorageTexture leaves no stale entry requirement or layout     *)
(*     transition on the command buffer.                                   *)
(*                                                                         *)
(* Trusted boundary / abstracted away:                                     *)
(*   - Per-channel normalized float clamping and 32-bit bit-cast math.     *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    StageAllChunksBeforeEncode,
    CommitLayoutOnlyOnAccept,
    RejectInsideConditionalScope

ASSUME {StageAllChunksBeforeEncode, CommitLayoutOnlyOnAccept,
        RejectInsideConditionalScope} \subseteq BOOLEAN

Queues == {"graphics", "compute", "copy"}
Chunks == {0, 1}
Values == {0, 1}
Layouts == {"common", "unorderedAccess", "copyDestination"}
OptionalLayouts == Layouts \cup {"none"}
ChunkFailures == {"none", "failChunk0", "failChunk1"}
ClearFailures == {"none", "failLayoutStage", "failEncodePrep"}
Phases == {"idle", "recording", "inFlight"}
Outcomes == {"none", "accepted", "rejected"}

VARIABLES
    cmdPhase,                   \* Phases
    queueType,                  \* Queues
    renderingActive,            \* BOOLEAN
    conditionalActive,          \* BOOLEAN
    bufLogical,                 \* BOOLEAN
    bufPhysical,                \* BOOLEAN
    texLogical,                 \* BOOLEAN
    texPhysical,                \* BOOLEAN
    viewLogical,                \* BOOLEAN
    committedBuf,               \* [Chunks -> Values]
    plannedBuf,                 \* [Chunks -> Values]
    chunkBarrierRecorded,       \* BOOLEAN: inter-chunk UAV barrier emitted
    committedTexLayout,         \* Layouts
    committedTexValue,          \* Values
    cmdEntryLayout,             \* OptionalLayouts: submit-time entry check
    cmdCurrentLayout,           \* OptionalLayouts: command-local exit layout
    plannedTexValue,            \* Values
    recordingRetainsBuf,        \* BOOLEAN
    recordingRetainsTex,        \* BOOLEAN
    inFlightRetainsBuf,         \* BOOLEAN
    inFlightRetainsTex,         \* BOOLEAN
    fillOrClearInConditional,   \* TRUE if fill/clear accepted in conditional scope
    leakedRejectedLayout,       \* TRUE if rejected clear mutated command layouts
    partialChunkEncoded,        \* TRUE if rejected 2-chunk fill encoded chunk 0
    lastOutcome                 \* Outcomes

coreVars == <<
    cmdPhase, queueType, renderingActive, conditionalActive,
    bufLogical, bufPhysical, texLogical, texPhysical, viewLogical,
    committedBuf, plannedBuf, chunkBarrierRecorded, committedTexLayout,
    committedTexValue, cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
    recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
    inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
    partialChunkEncoded
>>

vars == <<
    cmdPhase, queueType, renderingActive, conditionalActive,
    bufLogical, bufPhysical, texLogical, texPhysical, viewLogical,
    committedBuf, plannedBuf, chunkBarrierRecorded, committedTexLayout,
    committedTexValue, cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
    recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
    inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
    partialChunkEncoded, lastOutcome
>>

TypeOK ==
    /\ cmdPhase \in Phases
    /\ queueType \in Queues
    /\ renderingActive \in BOOLEAN
    /\ conditionalActive \in BOOLEAN
    /\ bufLogical \in BOOLEAN
    /\ bufPhysical \in BOOLEAN
    /\ texLogical \in BOOLEAN
    /\ texPhysical \in BOOLEAN
    /\ viewLogical \in BOOLEAN
    /\ committedBuf \in [Chunks -> Values]
    /\ plannedBuf \in [Chunks -> Values]
    /\ chunkBarrierRecorded \in BOOLEAN
    /\ committedTexLayout \in Layouts
    /\ committedTexValue \in Values
    /\ cmdEntryLayout \in OptionalLayouts
    /\ cmdCurrentLayout \in OptionalLayouts
    /\ plannedTexValue \in Values
    /\ recordingRetainsBuf \in BOOLEAN
    /\ recordingRetainsTex \in BOOLEAN
    /\ inFlightRetainsBuf \in BOOLEAN
    /\ inFlightRetainsTex \in BOOLEAN
    /\ fillOrClearInConditional \in BOOLEAN
    /\ leakedRejectedLayout \in BOOLEAN
    /\ partialChunkEncoded \in BOOLEAN
    /\ lastOutcome \in Outcomes

Init ==
    /\ cmdPhase = "idle"
    /\ queueType = "graphics"
    /\ renderingActive = FALSE
    /\ conditionalActive = FALSE
    /\ bufLogical = TRUE
    /\ bufPhysical = TRUE
    /\ texLogical = TRUE
    /\ texPhysical = TRUE
    /\ viewLogical = TRUE
    /\ committedBuf = [k \in Chunks |-> 0]
    /\ plannedBuf = [k \in Chunks |-> 0]
    /\ chunkBarrierRecorded = FALSE
    /\ committedTexLayout = "common"
    /\ committedTexValue = 0
    /\ cmdEntryLayout = "none"
    /\ cmdCurrentLayout = "none"
    /\ plannedTexValue = 0
    /\ recordingRetainsBuf = FALSE
    /\ recordingRetainsTex = FALSE
    /\ inFlightRetainsBuf = FALSE
    /\ inFlightRetainsTex = FALSE
    /\ fillOrClearInConditional = FALSE
    /\ leakedRejectedLayout = FALSE
    /\ partialChunkEncoded = FALSE
    /\ lastOutcome = "none"

Acquire(q) ==
    /\ cmdPhase = "idle"
    /\ cmdPhase' = "recording"
    /\ queueType' = q
    /\ renderingActive' = FALSE
    /\ conditionalActive' = FALSE
    /\ plannedBuf' = committedBuf
    /\ chunkBarrierRecorded' = FALSE
    /\ cmdEntryLayout' = "none"
    /\ cmdCurrentLayout' = "none"
    /\ plannedTexValue' = committedTexValue
    /\ recordingRetainsBuf' = FALSE
    /\ recordingRetainsTex' = FALSE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        bufLogical, bufPhysical, texLogical, texPhysical, viewLogical,
        committedBuf, committedTexLayout, committedTexValue,
        inFlightRetainsBuf, inFlightRetainsTex, fillOrClearInConditional,
        leakedRejectedLayout, partialChunkEncoded
       >>

ToggleRendering ==
    /\ cmdPhase = "recording"
    /\ queueType = "graphics"
    /\ ~conditionalActive
    /\ renderingActive' = ~renderingActive
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        cmdPhase, queueType, conditionalActive, bufLogical, bufPhysical,
        texLogical, texPhysical, viewLogical, committedBuf, plannedBuf,
        chunkBarrierRecorded, committedTexLayout, committedTexValue,
        cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
        recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
        inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
        partialChunkEncoded
       >>

ToggleConditional ==
    /\ cmdPhase = "recording"
    /\ queueType \in {"graphics", "compute"}
    /\ ~renderingActive
    /\ conditionalActive' = ~conditionalActive
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        cmdPhase, queueType, renderingActive, bufLogical, bufPhysical,
        texLogical, texPhysical, viewLogical, committedBuf, plannedBuf,
        chunkBarrierRecorded, committedTexLayout, committedTexValue,
        cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
        recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
        inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
        partialChunkEncoded
       >>

RecordDiscardTextureBarrier(afterLayout) ==
    /\ cmdPhase = "recording"
    /\ ~renderingActive
    /\ ~conditionalActive
    /\ texLogical
    /\ cmdCurrentLayout' = afterLayout
    /\ recordingRetainsTex' = TRUE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        cmdPhase, queueType, renderingActive, conditionalActive,
        bufLogical, bufPhysical, texLogical, texPhysical, viewLogical,
        committedBuf, plannedBuf, chunkBarrierRecorded, committedTexLayout,
        committedTexValue, cmdEntryLayout, plannedTexValue,
        recordingRetainsBuf, inFlightRetainsBuf, inFlightRetainsTex,
        fillOrClearInConditional, leakedRejectedLayout, partialChunkEncoded
       >>

AttemptFillBuffer(alignedValid, twoChunks, failMode) ==
    /\ cmdPhase = "recording"
    /\ (~twoChunks => failMode # "failChunk1")
    /\ LET val == 1 - committedBuf[0]
           valid ==
               /\ queueType \in {"graphics", "compute"}
               /\ ~renderingActive
               /\ (RejectInsideConditionalScope => ~conditionalActive)
               /\ bufLogical
               /\ alignedValid
       IN IF ~valid \/ failMode = "failChunk0"
          THEN /\ lastOutcome' = "rejected"
               /\ UNCHANGED coreVars
          ELSE IF failMode = "failChunk1"
               THEN IF StageAllChunksBeforeEncode
                    THEN /\ lastOutcome' = "rejected"
                         /\ UNCHANGED coreVars
                    ELSE /\ plannedBuf' = [plannedBuf EXCEPT ![0] = val]
                         /\ recordingRetainsBuf' = TRUE
                         /\ partialChunkEncoded' = TRUE
                         /\ lastOutcome' = "rejected"
                         /\ UNCHANGED <<
                             cmdPhase, queueType, renderingActive,
                             conditionalActive, bufLogical, bufPhysical,
                             texLogical, texPhysical, viewLogical,
                             committedBuf, chunkBarrierRecorded,
                             committedTexLayout, committedTexValue,
                             cmdEntryLayout, cmdCurrentLayout,
                             plannedTexValue, recordingRetainsTex,
                             inFlightRetainsBuf, inFlightRetainsTex,
                             fillOrClearInConditional, leakedRejectedLayout
                            >>
               ELSE /\ plannedBuf' =
                        IF twoChunks
                        THEN [k \in Chunks |-> val]
                        ELSE [plannedBuf EXCEPT ![0] = val]
                    /\ chunkBarrierRecorded' = (chunkBarrierRecorded \/ twoChunks)
                    /\ recordingRetainsBuf' = TRUE
                    /\ fillOrClearInConditional' =
                         (fillOrClearInConditional \/ conditionalActive)
                    /\ lastOutcome' = "accepted"
                    /\ UNCHANGED <<
                        cmdPhase, queueType, renderingActive,
                        conditionalActive, bufLogical, bufPhysical,
                        texLogical, texPhysical, viewLogical, committedBuf,
                        committedTexLayout, committedTexValue, cmdEntryLayout,
                        cmdCurrentLayout, plannedTexValue,
                        recordingRetainsTex, inFlightRetainsBuf,
                        inFlightRetainsTex, leakedRejectedLayout,
                        partialChunkEncoded
                       >>

AttemptClearStorageTexture(validViewAndValue, failMode) ==
    /\ cmdPhase = "recording"
    /\ LET val == 1 - committedTexValue
           valid ==
               /\ queueType \in {"graphics", "compute"}
               /\ ~renderingActive
               /\ (RejectInsideConditionalScope => ~conditionalActive)
               /\ texLogical
               /\ viewLogical
               /\ validViewAndValue
               /\ cmdCurrentLayout \in {"none", "unorderedAccess"}
           stagedEntry ==
               IF cmdCurrentLayout = "none" /\ cmdEntryLayout = "none"
               THEN "unorderedAccess"
               ELSE cmdEntryLayout
       IN IF ~valid \/ failMode = "failLayoutStage"
          THEN /\ lastOutcome' = "rejected"
               /\ UNCHANGED coreVars
          ELSE IF failMode = "failEncodePrep"
               THEN IF CommitLayoutOnlyOnAccept
                    THEN /\ lastOutcome' = "rejected"
                         /\ UNCHANGED coreVars
                    ELSE /\ cmdEntryLayout' = stagedEntry
                         /\ cmdCurrentLayout' = "unorderedAccess"
                         /\ leakedRejectedLayout' = TRUE
                         /\ lastOutcome' = "rejected"
                         /\ UNCHANGED <<
                             cmdPhase, queueType, renderingActive,
                             conditionalActive, bufLogical, bufPhysical,
                             texLogical, texPhysical, viewLogical,
                             committedBuf, plannedBuf, chunkBarrierRecorded,
                             committedTexLayout, committedTexValue,
                             plannedTexValue, recordingRetainsBuf,
                             recordingRetainsTex, inFlightRetainsBuf,
                             inFlightRetainsTex, fillOrClearInConditional,
                             partialChunkEncoded
                            >>
               ELSE /\ cmdEntryLayout' = stagedEntry
                    /\ cmdCurrentLayout' = "unorderedAccess"
                    /\ plannedTexValue' = val
                    /\ recordingRetainsTex' = TRUE
                    /\ fillOrClearInConditional' =
                         (fillOrClearInConditional \/ conditionalActive)
                    /\ lastOutcome' = "accepted"
                    /\ UNCHANGED <<
                        cmdPhase, queueType, renderingActive,
                        conditionalActive, bufLogical, bufPhysical,
                        texLogical, texPhysical, viewLogical, committedBuf,
                        plannedBuf, chunkBarrierRecorded, committedTexLayout,
                        committedTexValue, recordingRetainsBuf,
                        inFlightRetainsBuf, inFlightRetainsTex,
                        leakedRejectedLayout, partialChunkEncoded
                       >>

AttemptSubmit ==
    /\ cmdPhase = "recording"
    /\ LET scopesClosed == ~renderingActive /\ ~conditionalActive
           layoutMatches ==
               (cmdEntryLayout = "none" \/ cmdEntryLayout = committedTexLayout)
       IN IF scopesClosed /\ layoutMatches
          THEN /\ cmdPhase' = "inFlight"
               /\ committedBuf' = plannedBuf
               /\ committedTexValue' = plannedTexValue
               /\ committedTexLayout' =
                    IF cmdCurrentLayout = "none"
                    THEN committedTexLayout
                    ELSE cmdCurrentLayout
               /\ inFlightRetainsBuf' = recordingRetainsBuf
               /\ inFlightRetainsTex' = recordingRetainsTex
               /\ recordingRetainsBuf' = FALSE
               /\ recordingRetainsTex' = FALSE
               /\ cmdEntryLayout' = "none"
               /\ cmdCurrentLayout' = "none"
               /\ lastOutcome' = "accepted"
               /\ UNCHANGED <<
                   queueType, renderingActive, conditionalActive,
                   bufLogical, bufPhysical, texLogical, texPhysical,
                   viewLogical, plannedBuf, chunkBarrierRecorded,
                   plannedTexValue, fillOrClearInConditional,
                   leakedRejectedLayout, partialChunkEncoded
                  >>
          ELSE /\ lastOutcome' = "rejected"
               /\ UNCHANGED coreVars

Complete ==
    /\ cmdPhase = "inFlight"
    /\ cmdPhase' = "idle"
    /\ inFlightRetainsBuf' = FALSE
    /\ inFlightRetainsTex' = FALSE
    /\ bufPhysical' = bufLogical
    /\ texPhysical' = (texLogical \/ viewLogical)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        queueType, renderingActive, conditionalActive, bufLogical,
        texLogical, viewLogical, committedBuf, plannedBuf,
        chunkBarrierRecorded, committedTexLayout, committedTexValue,
        cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
        recordingRetainsBuf, recordingRetainsTex, fillOrClearInConditional,
        leakedRejectedLayout, partialChunkEncoded
       >>

Abandon ==
    /\ cmdPhase = "recording"
    /\ cmdPhase' = "idle"
    /\ renderingActive' = FALSE
    /\ conditionalActive' = FALSE
    /\ plannedBuf' = committedBuf
    /\ chunkBarrierRecorded' = FALSE
    /\ cmdEntryLayout' = "none"
    /\ cmdCurrentLayout' = "none"
    /\ plannedTexValue' = committedTexValue
    /\ recordingRetainsBuf' = FALSE
    /\ recordingRetainsTex' = FALSE
    /\ bufPhysical' = (bufLogical \/ inFlightRetainsBuf)
    /\ texPhysical' = (texLogical \/ viewLogical \/ inFlightRetainsTex)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        queueType, bufLogical, texLogical, viewLogical, committedBuf,
        committedTexLayout, committedTexValue, inFlightRetainsBuf,
        inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
        partialChunkEncoded
       >>

DestroyBuffer ==
    /\ bufLogical
    /\ bufLogical' = FALSE
    /\ bufPhysical' = (recordingRetainsBuf \/ inFlightRetainsBuf)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        cmdPhase, queueType, renderingActive, conditionalActive, texLogical,
        texPhysical, viewLogical, committedBuf, plannedBuf,
        chunkBarrierRecorded, committedTexLayout, committedTexValue,
        cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
        recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
        inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
        partialChunkEncoded
       >>

DestroyView ==
    /\ viewLogical
    /\ viewLogical' = FALSE
    /\ texPhysical' = (texLogical \/ recordingRetainsTex \/ inFlightRetainsTex)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        cmdPhase, queueType, renderingActive, conditionalActive, bufLogical,
        bufPhysical, texLogical, committedBuf, plannedBuf,
        chunkBarrierRecorded, committedTexLayout, committedTexValue,
        cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
        recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
        inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
        partialChunkEncoded
       >>

DestroyTexture ==
    /\ texLogical
    /\ texLogical' = FALSE
    /\ texPhysical' = (viewLogical \/ recordingRetainsTex \/ inFlightRetainsTex)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        cmdPhase, queueType, renderingActive, conditionalActive, bufLogical,
        bufPhysical, viewLogical, committedBuf, plannedBuf,
        chunkBarrierRecorded, committedTexLayout, committedTexValue,
        cmdEntryLayout, cmdCurrentLayout, plannedTexValue,
        recordingRetainsBuf, recordingRetainsTex, inFlightRetainsBuf,
        inFlightRetainsTex, fillOrClearInConditional, leakedRejectedLayout,
        partialChunkEncoded
       >>

Next ==
    \/ \E q \in Queues : Acquire(q)
    \/ ToggleRendering
    \/ ToggleConditional
    \/ \E l \in Layouts : RecordDiscardTextureBarrier(l)
    \/ AttemptFillBuffer(FALSE, FALSE, "none")
    \/ \E two \in BOOLEAN, fm \in ChunkFailures :
         AttemptFillBuffer(TRUE, two, fm)
    \/ AttemptClearStorageTexture(FALSE, "none")
    \/ \E fm \in ClearFailures :
         AttemptClearStorageTexture(TRUE, fm)
    \/ AttemptSubmit
    \/ Complete
    \/ Abandon
    \/ DestroyBuffer
    \/ DestroyView
    \/ DestroyTexture

Spec == Init /\ [][Next]_vars

\* Failed multi-chunk buffer fills never encode a partial prefix of chunks.
NoPartialChunkFill ==
    ~partialChunkEncoded

\* Rejected storage-texture clears leave no layout entry requirement or
\* command-local layout transition behind.
RejectedClearLeavesNoLayoutRequirement ==
    /\ ~leakedRejectedLayout
    /\ (~recordingRetainsTex =>
            (cmdEntryLayout = "none" /\ cmdCurrentLayout = "none"))

\* Neither fillBuffer nor clearStorageTexture is accepted inside conditional execution.
NoFillOrClearInConditionalScope ==
    ~fillOrClearInConditional

PhysicalLifetimesAndQueueGates ==
    /\ bufPhysical <=> (bufLogical \/ recordingRetainsBuf \/ inFlightRetainsBuf)
    /\ texPhysical <=>
        (texLogical \/ viewLogical \/ recordingRetainsTex \/ inFlightRetainsTex)
    /\ (queueType = "copy" => ~recordingRetainsBuf)
    /\ (cmdPhase = "inFlight" =>
            /\ ~renderingActive
            /\ ~conditionalActive
            /\ cmdEntryLayout = "none"
            /\ cmdCurrentLayout = "none")

Safety ==
    /\ NoPartialChunkFill
    /\ RejectedClearLeavesNoLayoutRequirement
    /\ NoFillOrClearInConditionalScope
    /\ PhysicalLifetimesAndQueueGates

StepSafety ==
    [][/\ (StageAllChunksBeforeEncode /\ CommitLayoutOnlyOnAccept
           /\ lastOutcome' = "rejected") => coreVars' = coreVars
       /\ (RejectInsideConditionalScope /\ conditionalActive
           /\ cmdPhase' = "recording") =>
            (plannedBuf' = plannedBuf /\ plannedTexValue' = plannedTexValue)]_vars
=============================================================================
