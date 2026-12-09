------------------------ MODULE ConditionalExecution ------------------------
(***************************************************************************)
(* Conditional execution (predication) scope validation, 8-byte uint64     *)
(* alignment and bounds checking, non-nesting enforcement, rendering-scope *)
(* boundary containment, unconditional-command rejection inside predicate  *)
(* scopes, buffer retention across recording and GPU flight, and submit    *)
(* balance gate.                                                           *)
(*                                                                         *)
(* Native correspondence:                                                  *)
(*   - src/D3D12/D3D12Query.cpp (QueryManager::beginConditionalExecution,  *)
(*     QueryManager::endConditionalExecution)                              *)
(*   - src/Vulkan/VulkanQueries.cpp (beginConditionalExecution,            *)
(*     endConditionalExecution via VK_EXT_conditional_rendering)           *)
(*   - src/D3D12/D3D12Queue.cpp (QueueManager::retainResource,             *)
(*     QueueManager::submit through resolveSubmissionCommands and          *)
(*     validateNoOpenRecordingScopes)                                      *)
(*   - src/Device.cpp (Device::submit through                              *)
(*     detail::validateCommandBufferReadyForSubmit in                      *)
(*     src/Internal/PortableValidation.h; rejectInsideConditionalExecution *)
(*     gating fillBuffer, clearStorageTexture, buffer-driven and host-span *)
(*     acceleration-structure builds/updates, copies, resolves, mipmaps,   *)
(*     ray dispatches, query resolves, beginRendering, and endRendering)   *)
(*   - src/C/rachis.cpp (rachis_command_begin_conditional_execution,       *)
(*     rachis_command_end_conditional_execution)                           *)
(*                                                                         *)
(* Contract modeled:                                                       *)
(*   - Conditional execution requires a graphics or compute command buffer *)
(*     (copy queues reject), no already-active scope, a valid operation    *)
(*     (equalZero or notEqualZero), a live buffer with predicate usage,    *)
(*     and (when EnforceAlignmentAndBounds = TRUE) an 8-byte aligned       *)
(*     offset whose 8-byte uint64 value fits inside bufferSize.            *)
(*   - When RejectUnconditionalInScope = TRUE, unconditional commands      *)
(*     (fillBuffer, clearStorageTexture, tlasFromBuffer, copyOrResolve)    *)
(*     are rejected while scopeActive holds.                               *)
(*   - When EnforceRenderingBoundary = TRUE, a rendering scope cannot      *)
(*     begin or end while conditional execution is active, so every        *)
(*     conditional scope begins and ends on the same side of rendering.    *)
(*   - Begin retains the predicate buffer in recording state and enables   *)
(*     native predication; End disables predication while preserving the   *)
(*     command buffer's retained buffer lease until completion/abandon.    *)
(*   - Rejected calls are failure-atomic across all command/buffer state.  *)
(*                                                                         *)
(* Trusted boundary / abstracted away:                                     *)
(*   - GPU-side asynchronous writes to the predicate uint64 value before   *)
(*     command execution (modeled as nondeterministic predicateZero).      *)
(***************************************************************************)
EXTENDS Naturals

CONSTANTS
    EnforceAlignmentAndBounds,
    RejectUnconditionalInScope,
    EnforceRenderingBoundary

ASSUME {EnforceAlignmentAndBounds, RejectUnconditionalInScope,
        EnforceRenderingBoundary} \subseteq BOOLEAN

PredicateAlignment == 8
PredicateValueBytes == 8
BufferSizes == {8, 16}
Offsets == {0, 4, 8, 16}
Queues == {"graphics", "compute", "copy"}
ValidOps == {"equalZero", "notEqualZero"}
Operations == {"equalZero", "notEqualZero", "invalidOp"}
UnconditionalOps ==
    {"fillBuffer", "clearStorageTexture", "tlasFromBuffer", "copyOrResolve"}
Phases == {"idle", "recording", "submitted"}
Outcomes == {"none", "accepted", "rejected"}

VARIABLES
    cmdPhase,                       \* Phases
    queueType,                      \* Queues
    logicalBufferAlive,             \* BOOLEAN
    physicalBufferAlive,            \* BOOLEAN
    bufferSize,                     \* BufferSizes
    hasPredicateUsage,              \* BOOLEAN
    renderingActive,                \* BOOLEAN: active render pass on graphics
    scopeActive,                    \* BOOLEAN: portable activeConditionalExecution
    begunInRendering,               \* BOOLEAN: renderingActive when scope opened
    nativePredicateEnabled,         \* BOOLEAN: native command-list predication
    activeOffset,                   \* Offsets: bound predicate byte offset
    recordingRetainsBuffer,         \* BOOLEAN: retained in recording command list
    inFlightRetainsBuffer,          \* BOOLEAN: retained in submitted batch
    predicatePasses,                \* BOOLEAN: comparison outcome for active scope
    conditionalCmdRecorded,         \* BOOLEAN: command recorded inside scope
    visibleEffect,                  \* BOOLEAN: command produced GPU-visible effect
    unconditionalInScopeRecorded,   \* BOOLEAN: unconditional op accepted in scope
    renderingBoundaryCrossed,       \* BOOLEAN: rendering boundary crossed active scope
    lastOutcome                     \* Outcomes

coreVars == <<cmdPhase, queueType, logicalBufferAlive, physicalBufferAlive,
              bufferSize, hasPredicateUsage, renderingActive, scopeActive,
              begunInRendering, nativePredicateEnabled, activeOffset,
              recordingRetainsBuffer, inFlightRetainsBuffer, predicatePasses,
              conditionalCmdRecorded, visibleEffect,
              unconditionalInScopeRecorded, renderingBoundaryCrossed>>
vars == <<cmdPhase, queueType, logicalBufferAlive, physicalBufferAlive,
          bufferSize, hasPredicateUsage, renderingActive, scopeActive,
          begunInRendering, nativePredicateEnabled, activeOffset,
          recordingRetainsBuffer, inFlightRetainsBuffer, predicatePasses,
          conditionalCmdRecorded, visibleEffect,
          unconditionalInScopeRecorded, renderingBoundaryCrossed,
          lastOutcome>>

RangeAlignedAndInBounds(offset, size) ==
    /\ (offset % PredicateAlignment) = 0
    /\ (offset + PredicateValueBytes) <= size

PredicateEvaluatesTrue(op, isZero) ==
    IF op = "equalZero" THEN isZero ELSE ~isZero

BeginValid(offset, op) ==
    /\ cmdPhase = "recording"
    /\ queueType \in {"graphics", "compute"}
    /\ op \in ValidOps
    /\ ~scopeActive
    /\ logicalBufferAlive
    /\ hasPredicateUsage
    /\ (EnforceAlignmentAndBounds => RangeAlignedAndInBounds(offset, bufferSize))

UnconditionalQueueValid(kind) ==
    kind \in {"fillBuffer", "clearStorageTexture", "tlasFromBuffer"} =>
        queueType \in {"graphics", "compute"}

TypeOK ==
    /\ cmdPhase \in Phases
    /\ queueType \in Queues
    /\ logicalBufferAlive \in BOOLEAN
    /\ physicalBufferAlive \in BOOLEAN
    /\ bufferSize \in BufferSizes
    /\ hasPredicateUsage \in BOOLEAN
    /\ renderingActive \in BOOLEAN
    /\ scopeActive \in BOOLEAN
    /\ begunInRendering \in BOOLEAN
    /\ nativePredicateEnabled \in BOOLEAN
    /\ activeOffset \in Offsets
    /\ recordingRetainsBuffer \in BOOLEAN
    /\ inFlightRetainsBuffer \in BOOLEAN
    /\ predicatePasses \in BOOLEAN
    /\ conditionalCmdRecorded \in BOOLEAN
    /\ visibleEffect \in BOOLEAN
    /\ unconditionalInScopeRecorded \in BOOLEAN
    /\ renderingBoundaryCrossed \in BOOLEAN
    /\ lastOutcome \in Outcomes

Init ==
    /\ cmdPhase = "idle"
    /\ queueType = "graphics"
    /\ logicalBufferAlive = FALSE
    /\ physicalBufferAlive = FALSE
    /\ bufferSize = 8
    /\ hasPredicateUsage = FALSE
    /\ renderingActive = FALSE
    /\ scopeActive = FALSE
    /\ begunInRendering = FALSE
    /\ nativePredicateEnabled = FALSE
    /\ activeOffset = 0
    /\ recordingRetainsBuffer = FALSE
    /\ inFlightRetainsBuffer = FALSE
    /\ predicatePasses = FALSE
    /\ conditionalCmdRecorded = FALSE
    /\ visibleEffect = FALSE
    /\ unconditionalInScopeRecorded = FALSE
    /\ renderingBoundaryCrossed = FALSE
    /\ lastOutcome = "none"

CreateBuffer(size, predUsage) ==
    /\ ~logicalBufferAlive
    /\ ~physicalBufferAlive
    /\ logicalBufferAlive' = TRUE
    /\ physicalBufferAlive' = TRUE
    /\ bufferSize' = size
    /\ hasPredicateUsage' = predUsage
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<cmdPhase, queueType, renderingActive, scopeActive,
                   begunInRendering, nativePredicateEnabled, activeOffset,
                   recordingRetainsBuffer, inFlightRetainsBuffer,
                   predicatePasses, conditionalCmdRecorded, visibleEffect,
                   unconditionalInScopeRecorded, renderingBoundaryCrossed>>

DestroyBuffer ==
    /\ logicalBufferAlive
    /\ logicalBufferAlive' = FALSE
    /\ physicalBufferAlive' = (recordingRetainsBuffer \/ inFlightRetainsBuffer)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<cmdPhase, queueType, bufferSize, hasPredicateUsage,
                   renderingActive, scopeActive, begunInRendering,
                   nativePredicateEnabled, activeOffset,
                   recordingRetainsBuffer, inFlightRetainsBuffer,
                   predicatePasses, conditionalCmdRecorded, visibleEffect,
                   unconditionalInScopeRecorded, renderingBoundaryCrossed>>

Acquire(q) ==
    /\ cmdPhase = "idle"
    /\ cmdPhase' = "recording"
    /\ queueType' = q
    /\ renderingActive' = FALSE
    /\ scopeActive' = FALSE
    /\ begunInRendering' = FALSE
    /\ nativePredicateEnabled' = FALSE
    /\ activeOffset' = 0
    /\ recordingRetainsBuffer' = FALSE
    /\ predicatePasses' = FALSE
    /\ conditionalCmdRecorded' = FALSE
    /\ visibleEffect' = FALSE
    /\ unconditionalInScopeRecorded' = FALSE
    /\ renderingBoundaryCrossed' = FALSE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<logicalBufferAlive, physicalBufferAlive, bufferSize,
                   hasPredicateUsage, inFlightRetainsBuffer>>

AttemptBeginRendering ==
    IF cmdPhase = "recording" /\ queueType = "graphics" /\ ~renderingActive
       /\ (EnforceRenderingBoundary => ~scopeActive)
    THEN /\ renderingActive' = TRUE
         /\ renderingBoundaryCrossed' = (renderingBoundaryCrossed \/ scopeActive)
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<cmdPhase, queueType, logicalBufferAlive,
                        physicalBufferAlive, bufferSize, hasPredicateUsage,
                        scopeActive, begunInRendering, nativePredicateEnabled,
                        activeOffset, recordingRetainsBuffer,
                        inFlightRetainsBuffer, predicatePasses,
                        conditionalCmdRecorded, visibleEffect,
                        unconditionalInScopeRecorded>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

AttemptEndRendering ==
    IF cmdPhase = "recording" /\ queueType = "graphics" /\ renderingActive
       /\ (EnforceRenderingBoundary => ~scopeActive)
    THEN /\ renderingActive' = FALSE
         /\ renderingBoundaryCrossed' = (renderingBoundaryCrossed \/ scopeActive)
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<cmdPhase, queueType, logicalBufferAlive,
                        physicalBufferAlive, bufferSize, hasPredicateUsage,
                        scopeActive, begunInRendering, nativePredicateEnabled,
                        activeOffset, recordingRetainsBuffer,
                        inFlightRetainsBuffer, predicatePasses,
                        conditionalCmdRecorded, visibleEffect,
                        unconditionalInScopeRecorded>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

AttemptBegin(offset, op, predicateZero) ==
    IF BeginValid(offset, op)
    THEN /\ scopeActive' = TRUE
         /\ begunInRendering' = renderingActive
         /\ nativePredicateEnabled' = TRUE
         /\ activeOffset' = offset
         /\ recordingRetainsBuffer' = TRUE
         /\ predicatePasses' = PredicateEvaluatesTrue(op, predicateZero)
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<cmdPhase, queueType, logicalBufferAlive,
                        physicalBufferAlive, bufferSize, hasPredicateUsage,
                        renderingActive, inFlightRetainsBuffer,
                        conditionalCmdRecorded, visibleEffect,
                        unconditionalInScopeRecorded,
                        renderingBoundaryCrossed>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

AttemptEnd ==
    IF cmdPhase = "recording" /\ queueType \in {"graphics", "compute"}
       /\ scopeActive
       /\ (EnforceRenderingBoundary => renderingActive = begunInRendering)
    THEN /\ scopeActive' = FALSE
         /\ begunInRendering' = FALSE
         /\ nativePredicateEnabled' = FALSE
         /\ activeOffset' = 0
         /\ predicatePasses' = FALSE
         /\ renderingBoundaryCrossed' =
              (renderingBoundaryCrossed \/ (renderingActive # begunInRendering))
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<cmdPhase, queueType, logicalBufferAlive,
                        physicalBufferAlive, bufferSize, hasPredicateUsage,
                        renderingActive, recordingRetainsBuffer,
                        inFlightRetainsBuffer, conditionalCmdRecorded,
                        visibleEffect, unconditionalInScopeRecorded>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

AttemptConditionalCommand ==
    IF cmdPhase = "recording" /\ scopeActive
    THEN /\ conditionalCmdRecorded' = TRUE
         /\ visibleEffect' = (visibleEffect \/ predicatePasses)
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<cmdPhase, queueType, logicalBufferAlive,
                        physicalBufferAlive, bufferSize, hasPredicateUsage,
                        renderingActive, scopeActive, begunInRendering,
                        nativePredicateEnabled, activeOffset,
                        recordingRetainsBuffer, inFlightRetainsBuffer,
                        predicatePasses, unconditionalInScopeRecorded,
                        renderingBoundaryCrossed>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

AttemptUnconditionalCommand(kind) ==
    IF cmdPhase = "recording" /\ ~renderingActive
       /\ UnconditionalQueueValid(kind)
       /\ (RejectUnconditionalInScope => ~scopeActive)
    THEN /\ unconditionalInScopeRecorded' =
              (unconditionalInScopeRecorded \/ scopeActive)
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<cmdPhase, queueType, logicalBufferAlive,
                        physicalBufferAlive, bufferSize, hasPredicateUsage,
                        renderingActive, scopeActive, begunInRendering,
                        nativePredicateEnabled, activeOffset,
                        recordingRetainsBuffer, inFlightRetainsBuffer,
                        predicatePasses, conditionalCmdRecorded, visibleEffect,
                        renderingBoundaryCrossed>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

AttemptSubmit ==
    IF cmdPhase = "recording" /\ ~scopeActive /\ ~renderingActive
    THEN /\ cmdPhase' = "submitted"
         /\ recordingRetainsBuffer' = FALSE
         /\ inFlightRetainsBuffer' = recordingRetainsBuffer
         /\ lastOutcome' = "accepted"
         /\ UNCHANGED <<queueType, logicalBufferAlive, physicalBufferAlive,
                        bufferSize, hasPredicateUsage, renderingActive,
                        scopeActive, begunInRendering, nativePredicateEnabled,
                        activeOffset, predicatePasses, conditionalCmdRecorded,
                        visibleEffect, unconditionalInScopeRecorded,
                        renderingBoundaryCrossed>>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

Complete ==
    /\ cmdPhase = "submitted"
    /\ cmdPhase' = "idle"
    /\ queueType' = "graphics"
    /\ inFlightRetainsBuffer' = FALSE
    /\ physicalBufferAlive' = logicalBufferAlive
    /\ conditionalCmdRecorded' = FALSE
    /\ visibleEffect' = FALSE
    /\ unconditionalInScopeRecorded' = FALSE
    /\ renderingBoundaryCrossed' = FALSE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<logicalBufferAlive, bufferSize, hasPredicateUsage,
                   renderingActive, scopeActive, begunInRendering,
                   nativePredicateEnabled, activeOffset,
                   recordingRetainsBuffer, predicatePasses>>

Abandon ==
    /\ cmdPhase = "recording"
    /\ cmdPhase' = "idle"
    /\ queueType' = "graphics"
    /\ renderingActive' = FALSE
    /\ scopeActive' = FALSE
    /\ begunInRendering' = FALSE
    /\ nativePredicateEnabled' = FALSE
    /\ activeOffset' = 0
    /\ recordingRetainsBuffer' = FALSE
    /\ predicatePasses' = FALSE
    /\ conditionalCmdRecorded' = FALSE
    /\ visibleEffect' = FALSE
    /\ unconditionalInScopeRecorded' = FALSE
    /\ renderingBoundaryCrossed' = FALSE
    /\ physicalBufferAlive' = (logicalBufferAlive \/ inFlightRetainsBuffer)
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<logicalBufferAlive, bufferSize, hasPredicateUsage,
                   inFlightRetainsBuffer>>

Next ==
    \/ \E sz \in BufferSizes, pu \in BOOLEAN : CreateBuffer(sz, pu)
    \/ DestroyBuffer
    \/ \E q \in Queues : Acquire(q)
    \/ AttemptBeginRendering
    \/ AttemptEndRendering
    \/ \E off \in Offsets, op \in Operations, pz \in BOOLEAN :
         AttemptBegin(off, op, pz)
    \/ AttemptEnd
    \/ AttemptConditionalCommand
    \/ \E kind \in UnconditionalOps : AttemptUnconditionalCommand(kind)
    \/ AttemptSubmit
    \/ Complete
    \/ Abandon

Spec == Init /\ [][Next]_vars

NativeScopeMatchesPortableScope ==
    scopeActive <=> nativePredicateEnabled

ActiveScopeValidAndRetained ==
    scopeActive =>
        /\ cmdPhase = "recording"
        /\ queueType \in {"graphics", "compute"}
        /\ recordingRetainsBuffer
        /\ hasPredicateUsage
        /\ physicalBufferAlive

\* Every active predication binding references an 8-byte aligned uint64
\* wholly contained inside the retained predicate buffer.
ActivePredicateRangeAlignedAndInBounds ==
    scopeActive => RangeAlignedAndInBounds(activeOffset, bufferSize)

\* Unconditional commands (fillBuffer, clearStorageTexture, buffer-driven TLAS
\* builds/updates, copies/resolves) are never accepted inside an active scope.
NoUnconditionalCommandInScope ==
    ~unconditionalInScopeRecorded

\* Rendering scopes never open or close across an active conditional scope.
RenderingBoundaryRespected ==
    /\ ~renderingBoundaryCrossed
    /\ (scopeActive => (renderingActive <=> begunInRendering))

PhysicalBufferLifetimeExact ==
    physicalBufferAlive <=>
        (logicalBufferAlive \/ recordingRetainsBuffer \/ inFlightRetainsBuffer)

SubmittedStateBalanced ==
    cmdPhase = "submitted" =>
        /\ ~renderingActive
        /\ ~scopeActive
        /\ ~nativePredicateEnabled
        /\ ~recordingRetainsBuffer

VisibleEffectsRequireRecordedCommand ==
    visibleEffect => conditionalCmdRecorded

Safety ==
    /\ NativeScopeMatchesPortableScope
    /\ ActiveScopeValidAndRetained
    /\ ActivePredicateRangeAlignedAndInBounds
    /\ NoUnconditionalCommandInScope
    /\ RenderingBoundaryRespected
    /\ PhysicalBufferLifetimeExact
    /\ SubmittedStateBalanced
    /\ VisibleEffectsRequireRecordedCommand

StepSafety ==
    [][/\ (lastOutcome' = "rejected" => coreVars' = coreVars)
       /\ ((cmdPhase = "recording" /\ cmdPhase' = "submitted") =>
              inFlightRetainsBuffer' = recordingRetainsBuffer)]_vars
=============================================================================
