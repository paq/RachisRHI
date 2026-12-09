------------------------ MODULE GraphicsCommandState ------------------------
(***************************************************************************)
(* Graphics render-pass state, depth-stencil format-plane validation       *)
(* (`d32Float` vs `d24UnormS8Uint` and `d32FloatS8Uint`), pipeline         *)
(* attachment-signature matching, pipeline-scoped binding invalidation,    *)
(* per-face dynamic stencil-reference completeness, and pipeline retention *)
(* in `src/D3D12/D3D12CommandRecording.cpp` (rendering scopes,             *)
(* `PipelineManager::bindGraphicsPipeline`, `setStencilReference`, dynamic *)
(* state, and draw readiness), `src/D3D12/D3D12Pipeline.cpp` (graphics     *)
(* pipeline records and destruction), `src/D3D12/D3D12Queue.cpp`,          *)
(* `src/Vulkan/VulkanPipelines.cpp`, `src/Vulkan/VulkanGraphics.cpp`,      *)
(* `src/Metal/MetalPipelines.mm`, `src/Metal/MetalEncoding.mm`,            *)
(* `src/Internal/TextureFormatRules.h`, and `src/C/rachis.cpp`             *)
(* (`rachis_graphics_pipeline_create`,                                     *)
(* `rachis_command_set_stencil_reference`).                                *)
(*                                                                         *)
(* Models a non-stencil pipeline (`0`, targeting `d32FloatS8Uint`) and a   *)
(* stencil-enabled pipeline (`1`, targeting a selected depth-stencil       *)
(* format in `DepthFormats`).                                              *)
(*   - RequireStencilPlaneForStencilTest (TRUE in the design) admits       *)
(*     stencil-enabled pipeline creation only for formats carrying a       *)
(*     stencil plane (`d24UnormS8Uint` and `d32FloatS8Uint`), rejecting    *)
(*     `none` and `d32Float` atomically.                                   *)
(*   - RequireBothStencilFacesSet (TRUE in the design) requires both       *)
(*     `front` and `back` stencil references to be set since the last      *)
(*     `bindGraphicsPipeline` (via `frontAndBack`, or independent `front`  *)
(*     and `back` calls when `independentStencilSupported` holds) before   *)
(*     accepting a draw on a stencil-enabled pipeline.                     *)
(*                                                                         *)
(* Abstracted: attachment clear/load pixel values, push constants, and     *)
(* native root-signature descriptor heaps.                                 *)
(***************************************************************************)
EXTENDS Integers

CONSTANTS
    RequireStencilPlaneForStencilTest,
    RequireBothStencilFacesSet

ASSUME {RequireStencilPlaneForStencilTest,
        RequireBothStencilFacesSet} \subseteq BOOLEAN

Pipelines == {0, 1}
DepthFormats == {"none", "d32Float", "d24UnormS8Uint", "d32FloatS8Uint"}
ClosedRender == "closed"
RenderStates == {ClosedRender} \cup DepthFormats
StencilFaces == {"front", "back"}
FaceSelectors == {"front", "back", "frontAndBack"}
Slots == {0, 1}
VertexSlots == {0, 1}
MaxDraws == 2
None == -1
Outcomes == {"none", "accepted", "rejected"}

FormatHasDepth(fmt) ==
    fmt # "none"

FormatHasStencil(fmt) ==
    fmt \in {"d24UnormS8Uint", "d32FloatS8Uint"}

FacesForSelector(selector) ==
    IF selector = "front"
    THEN {"front"}
    ELSE IF selector = "back"
         THEN {"back"}
         ELSE StencilFaces

VARIABLES
    independentStencilSupported,    \* capability for front-only / back-only ref
    logicalPipelineAlive,           \* public handle liveness in [Pipelines -> BOOLEAN]
    physicalPipelineAlive,          \* native PSO liveness in [Pipelines -> BOOLEAN]
    pipelineFormat,                 \* depth-stencil format of each pipeline
    recordingReferences,            \* pipelines retained by active recording
    inFlightReferences,             \* pipelines retained by in-flight submission
    recordedWork,                   \* TRUE once any render pass or command recorded
    inFlight,                       \* TRUE while submitted command buffer is in flight
    renderFormat,                   \* active render-pass format, or ClosedRender
    activePipeline,                 \* bound pipeline in Pipelines, or None
    boundPipelineForSlot,           \* pipeline under which each binding slot was bound
    boundVertexBuffers,             \* bound vertex-buffer flags in [VertexSlots -> BOOLEAN]
    indexBufferBound,               \* TRUE when index buffer bound for activePipeline
    viewportSet,                    \* TRUE once setViewport ran in current pass
    scissorSet,                     \* TRUE once setScissor ran in current pass
    blendConstantsRequired,         \* TRUE when activePipeline uses blend constants
    blendConstantsSet,              \* TRUE once setBlendConstants ran in current pass
    stencilReferenceRequired,       \* TRUE when activePipeline enables stencil test
    stencilFacesSet,                \* subset of StencilFaces set since bindPipeline
    drewWithIncompleteStencilFaces, \* TRUE if stencil draw ran without both faces set
    draws,                          \* accepted draw count in active recording
    lastOutcome                     \* outcome of latest step in Outcomes

coreVars == <<
    independentStencilSupported, logicalPipelineAlive, physicalPipelineAlive,
    pipelineFormat, recordingReferences, inFlightReferences, recordedWork,
    inFlight, renderFormat, activePipeline, boundPipelineForSlot,
    boundVertexBuffers, indexBufferBound, viewportSet, scissorSet,
    blendConstantsRequired, blendConstantsSet, stencilReferenceRequired,
    stencilFacesSet, drewWithIncompleteStencilFaces, draws
>>

vars == <<
    independentStencilSupported, logicalPipelineAlive, physicalPipelineAlive,
    pipelineFormat, recordingReferences, inFlightReferences, recordedWork,
    inFlight, renderFormat, activePipeline, boundPipelineForSlot,
    boundVertexBuffers, indexBufferBound, viewportSet, scissorSet,
    blendConstantsRequired, blendConstantsSet, stencilReferenceRequired,
    stencilFacesSet, drewWithIncompleteStencilFaces, draws, lastOutcome
>>

PipelineStencilEnabled(pipeline) ==
    pipeline = 1

RequiredSet(pipeline, slot) ==
    slot = 0 \/ pipeline = 1

RequiredVertexBuffer(pipeline, slot) ==
    pipeline = 1 /\ slot = 0

BindingsComplete(pipeline) ==
    \A slot \in Slots :
        RequiredSet(pipeline, slot) => boundPipelineForSlot[slot] = pipeline

VertexBuffersComplete(pipeline) ==
    \A slot \in VertexSlots :
        RequiredVertexBuffer(pipeline, slot) => boundVertexBuffers[slot]

StencilReferenceReady ==
    IF ~stencilReferenceRequired
    THEN TRUE
    ELSE IF RequireBothStencilFacesSet
         THEN stencilFacesSet = StencilFaces
         ELSE stencilFacesSet # {}

GraphicsStateComplete(indexed) ==
    /\ renderFormat \in DepthFormats
    /\ activePipeline \in Pipelines
    /\ renderFormat = pipelineFormat[activePipeline]
    /\ BindingsComplete(activePipeline)
    /\ VertexBuffersComplete(activePipeline)
    /\ viewportSet
    /\ scissorSet
    /\ (~blendConstantsRequired \/ blendConstantsSet)
    /\ StencilReferenceReady
    /\ (~indexed \/ indexBufferBound)

Retained(pipeline) ==
    pipeline \in recordingReferences \/ pipeline \in inFlightReferences

Init ==
    /\ independentStencilSupported \in BOOLEAN
    /\ logicalPipelineAlive = [p \in Pipelines |-> FALSE]
    /\ physicalPipelineAlive = [p \in Pipelines |-> FALSE]
    /\ pipelineFormat = [p \in Pipelines |-> "d32FloatS8Uint"]
    /\ recordingReferences = {}
    /\ inFlightReferences = {}
    /\ recordedWork = FALSE
    /\ inFlight = FALSE
    /\ renderFormat = ClosedRender
    /\ activePipeline = None
    /\ boundPipelineForSlot = [s \in Slots |-> None]
    /\ boundVertexBuffers = [v \in VertexSlots |-> FALSE]
    /\ indexBufferBound = FALSE
    /\ viewportSet = FALSE
    /\ scissorSet = FALSE
    /\ blendConstantsRequired = FALSE
    /\ blendConstantsSet = FALSE
    /\ stencilReferenceRequired = FALSE
    /\ stencilFacesSet = {}
    /\ drewWithIncompleteStencilFaces = FALSE
    /\ draws = 0
    /\ lastOutcome = "none"

createBasePipeline ==
    /\ ~logicalPipelineAlive[0]
    /\ ~physicalPipelineAlive[0]
    /\ logicalPipelineAlive' = [logicalPipelineAlive EXCEPT ![0] = TRUE]
    /\ physicalPipelineAlive' = [physicalPipelineAlive EXCEPT ![0] = TRUE]
    /\ pipelineFormat' = [pipelineFormat EXCEPT ![0] = "d32FloatS8Uint"]
    /\ lastOutcome' = "accepted"
    /\ UNCHANGED <<
        independentStencilSupported, recordingReferences, inFlightReferences,
        recordedWork, inFlight, renderFormat, activePipeline,
        boundPipelineForSlot, boundVertexBuffers, indexBufferBound,
        viewportSet, scissorSet, blendConstantsRequired, blendConstantsSet,
        stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

attemptCreateStencilPipeline(fmt) ==
    /\ ~logicalPipelineAlive[1]
    /\ ~physicalPipelineAlive[1]
    /\ IF RequireStencilPlaneForStencilTest => FormatHasStencil(fmt)
       THEN /\ logicalPipelineAlive' = [logicalPipelineAlive EXCEPT ![1] = TRUE]
            /\ physicalPipelineAlive' = [physicalPipelineAlive EXCEPT ![1] = TRUE]
            /\ pipelineFormat' = [pipelineFormat EXCEPT ![1] = fmt]
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                independentStencilSupported, recordingReferences,
                inFlightReferences, recordedWork, inFlight, renderFormat,
                activePipeline, boundPipelineForSlot, boundVertexBuffers,
                indexBufferBound, viewportSet, scissorSet,
                blendConstantsRequired, blendConstantsSet,
                stencilReferenceRequired, stencilFacesSet,
                drewWithIncompleteStencilFaces, draws
               >>
       ELSE /\ lastOutcome' = "rejected"
            /\ UNCHANGED coreVars

destroyPipeline(pipeline) ==
    /\ logicalPipelineAlive[pipeline]
    /\ logicalPipelineAlive' = [logicalPipelineAlive EXCEPT ![pipeline] = FALSE]
    /\ physicalPipelineAlive' =
        [physicalPipelineAlive EXCEPT ![pipeline] = Retained(pipeline)]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundPipelineForSlot, boundVertexBuffers,
        indexBufferBound, viewportSet, scissorSet, blendConstantsRequired,
        blendConstantsSet, stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

beginRendering(fmt) ==
    /\ ~inFlight
    /\ renderFormat = ClosedRender
    /\ recordedWork' = TRUE
    /\ renderFormat' = fmt
    /\ activePipeline' = None
    /\ boundPipelineForSlot' = [s \in Slots |-> None]
    /\ boundVertexBuffers' = [v \in VertexSlots |-> FALSE]
    /\ indexBufferBound' = FALSE
    /\ viewportSet' = FALSE
    /\ scissorSet' = FALSE
    /\ blendConstantsRequired' = FALSE
    /\ blendConstantsSet' = FALSE
    /\ stencilReferenceRequired' = FALSE
    /\ stencilFacesSet' = {}
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, inFlight, drewWithIncompleteStencilFaces, draws
       >>

endRendering ==
    /\ ~inFlight
    /\ renderFormat \in DepthFormats
    /\ renderFormat' = ClosedRender
    /\ activePipeline' = None
    /\ boundPipelineForSlot' = [s \in Slots |-> None]
    /\ boundVertexBuffers' = [v \in VertexSlots |-> FALSE]
    /\ indexBufferBound' = FALSE
    /\ viewportSet' = FALSE
    /\ scissorSet' = FALSE
    /\ blendConstantsRequired' = FALSE
    /\ blendConstantsSet' = FALSE
    /\ stencilReferenceRequired' = FALSE
    /\ stencilFacesSet' = {}
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight,
        drewWithIncompleteStencilFaces, draws
       >>

\* Matches PipelineManager::bindGraphicsPipeline across D3D12, Vulkan, and Metal:
\* resets boundBindingSets, vertex/index buffers, and stencilReferenceFacesSet
\* while preserving viewport, scissor, and blendConstantsSet.
attemptBindPipeline(pipeline) ==
    LET accepted ==
            /\ renderFormat = pipelineFormat[pipeline]
            /\ logicalPipelineAlive[pipeline]
            /\ physicalPipelineAlive[pipeline]
    IN /\ ~inFlight
       /\ renderFormat \in DepthFormats
       /\ IF accepted
          THEN /\ recordingReferences' = recordingReferences \cup {pipeline}
               /\ recordedWork' = TRUE
               /\ activePipeline' = pipeline
               /\ boundPipelineForSlot' = [s \in Slots |-> None]
               /\ boundVertexBuffers' = [v \in VertexSlots |-> FALSE]
               /\ indexBufferBound' = FALSE
               /\ blendConstantsRequired' = (pipeline = 1)
               /\ stencilReferenceRequired' = PipelineStencilEnabled(pipeline)
               /\ stencilFacesSet' = {}
               /\ UNCHANGED <<
                    independentStencilSupported, logicalPipelineAlive,
                    physicalPipelineAlive, pipelineFormat, inFlightReferences,
                    inFlight, renderFormat, viewportSet, scissorSet,
                    blendConstantsSet, drewWithIncompleteStencilFaces, draws
                  >>
          ELSE UNCHANGED coreVars
       /\ lastOutcome' = IF accepted THEN "accepted" ELSE "rejected"

bindSet(slot) ==
    /\ ~inFlight
    /\ activePipeline \in Pipelines
    /\ RequiredSet(activePipeline, slot)
    /\ boundPipelineForSlot' = [boundPipelineForSlot EXCEPT ![slot] = activePipeline]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundVertexBuffers, indexBufferBound, viewportSet,
        scissorSet, blendConstantsRequired, blendConstantsSet,
        stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

bindVertexBuffer(slot) ==
    /\ ~inFlight
    /\ activePipeline \in Pipelines
    /\ RequiredVertexBuffer(activePipeline, slot)
    /\ boundVertexBuffers' = [boundVertexBuffers EXCEPT ![slot] = TRUE]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundPipelineForSlot, indexBufferBound, viewportSet,
        scissorSet, blendConstantsRequired, blendConstantsSet,
        stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

bindIndexBuffer ==
    /\ ~inFlight
    /\ activePipeline \in Pipelines
    /\ indexBufferBound' = TRUE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundPipelineForSlot, boundVertexBuffers, viewportSet,
        scissorSet, blendConstantsRequired, blendConstantsSet,
        stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

setViewport ==
    /\ ~inFlight
    /\ renderFormat \in DepthFormats
    /\ viewportSet' = TRUE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundPipelineForSlot, boundVertexBuffers,
        indexBufferBound, scissorSet, blendConstantsRequired,
        blendConstantsSet, stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

setScissor ==
    /\ ~inFlight
    /\ renderFormat \in DepthFormats
    /\ scissorSet' = TRUE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundPipelineForSlot, boundVertexBuffers,
        indexBufferBound, viewportSet, blendConstantsRequired,
        blendConstantsSet, stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

setBlendConstants ==
    /\ ~inFlight
    /\ renderFormat \in DepthFormats
    /\ blendConstantsSet' = TRUE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, recordingReferences,
        inFlightReferences, recordedWork, inFlight, renderFormat,
        activePipeline, boundPipelineForSlot, boundVertexBuffers,
        indexBufferBound, viewportSet, scissorSet, blendConstantsRequired,
        stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

attemptSetStencilReference(selector, valid8Bit) ==
    LET accepted ==
            /\ renderFormat \in DepthFormats
            /\ valid8Bit
            /\ (selector \in {"front", "back"} => independentStencilSupported)
    IN /\ ~inFlight
       /\ IF accepted
          THEN /\ stencilFacesSet' =
                    (stencilFacesSet \cup FacesForSelector(selector))
               /\ UNCHANGED <<
                    independentStencilSupported, logicalPipelineAlive,
                    physicalPipelineAlive, pipelineFormat, recordingReferences,
                    inFlightReferences, recordedWork, inFlight, renderFormat,
                    activePipeline, boundPipelineForSlot, boundVertexBuffers,
                    indexBufferBound, viewportSet, scissorSet,
                    blendConstantsRequired, blendConstantsSet,
                    stencilReferenceRequired, drewWithIncompleteStencilFaces,
                    draws
                  >>
          ELSE UNCHANGED coreVars
       /\ lastOutcome' = IF accepted THEN "accepted" ELSE "rejected"

attemptDraw(indexed) ==
    LET accepted == GraphicsStateComplete(indexed)
    IN /\ ~inFlight
       /\ draws < MaxDraws
       /\ IF accepted
          THEN /\ draws' = draws + 1
               /\ recordedWork' = TRUE
               /\ drewWithIncompleteStencilFaces' =
                    (drewWithIncompleteStencilFaces
                     \/ (stencilReferenceRequired
                         /\ stencilFacesSet # StencilFaces))
               /\ UNCHANGED <<
                    independentStencilSupported, logicalPipelineAlive,
                    physicalPipelineAlive, pipelineFormat,
                    recordingReferences, inFlightReferences, inFlight,
                    renderFormat, activePipeline, boundPipelineForSlot,
                    boundVertexBuffers, indexBufferBound, viewportSet,
                    scissorSet, blendConstantsRequired, blendConstantsSet,
                    stencilReferenceRequired, stencilFacesSet
                  >>
          ELSE UNCHANGED coreVars
       /\ lastOutcome' = IF accepted THEN "accepted" ELSE "rejected"

submit ==
    /\ ~inFlight
    /\ renderFormat = ClosedRender
    /\ recordedWork
    /\ recordingReferences' = {}
    /\ inFlightReferences' = recordingReferences
    /\ recordedWork' = FALSE
    /\ inFlight' = TRUE
    /\ activePipeline' = None
    /\ boundPipelineForSlot' = [s \in Slots |-> None]
    /\ boundVertexBuffers' = [v \in VertexSlots |-> FALSE]
    /\ indexBufferBound' = FALSE
    /\ viewportSet' = FALSE
    /\ scissorSet' = FALSE
    /\ blendConstantsRequired' = FALSE
    /\ blendConstantsSet' = FALSE
    /\ stencilReferenceRequired' = FALSE
    /\ stencilFacesSet' = {}
    /\ draws' = 0
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive,
        physicalPipelineAlive, pipelineFormat, renderFormat,
        drewWithIncompleteStencilFaces
       >>

complete ==
    /\ inFlight
    /\ physicalPipelineAlive' =
        [p \in Pipelines |-> logicalPipelineAlive[p] \/ p \in recordingReferences]
    /\ inFlightReferences' = {}
    /\ inFlight' = FALSE
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive, pipelineFormat,
        recordingReferences, recordedWork, renderFormat, activePipeline,
        boundPipelineForSlot, boundVertexBuffers, indexBufferBound,
        viewportSet, scissorSet, blendConstantsRequired, blendConstantsSet,
        stencilReferenceRequired, stencilFacesSet,
        drewWithIncompleteStencilFaces, draws
       >>

abandon ==
    /\ ~inFlight
    /\ recordedWork
    /\ physicalPipelineAlive' =
        [p \in Pipelines |-> logicalPipelineAlive[p] \/ p \in inFlightReferences]
    /\ recordingReferences' = {}
    /\ recordedWork' = FALSE
    /\ renderFormat' = ClosedRender
    /\ activePipeline' = None
    /\ boundPipelineForSlot' = [s \in Slots |-> None]
    /\ boundVertexBuffers' = [v \in VertexSlots |-> FALSE]
    /\ indexBufferBound' = FALSE
    /\ viewportSet' = FALSE
    /\ scissorSet' = FALSE
    /\ blendConstantsRequired' = FALSE
    /\ blendConstantsSet' = FALSE
    /\ stencilReferenceRequired' = FALSE
    /\ stencilFacesSet' = {}
    /\ draws' = 0
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        independentStencilSupported, logicalPipelineAlive, pipelineFormat,
        inFlightReferences, inFlight, drewWithIncompleteStencilFaces
       >>

Next ==
    \/ createBasePipeline
    \/ \E fmt \in DepthFormats : attemptCreateStencilPipeline(fmt)
    \/ \E p \in Pipelines :
        \/ destroyPipeline(p)
        \/ attemptBindPipeline(p)
    \/ \E fmt \in DepthFormats : beginRendering(fmt)
    \/ endRendering
    \/ \E s \in Slots : bindSet(s)
    \/ \E v \in VertexSlots : bindVertexBuffer(v)
    \/ bindIndexBuffer
    \/ setViewport
    \/ setScissor
    \/ setBlendConstants
    \/ \E sel \in FaceSelectors, ok \in BOOLEAN :
        attemptSetStencilReference(sel, ok)
    \/ \E idx \in BOOLEAN : attemptDraw(idx)
    \/ submit
    \/ complete
    \/ abandon

Spec == Init /\ [][Next]_vars

TypeOK ==
    /\ independentStencilSupported \in BOOLEAN
    /\ logicalPipelineAlive \in [Pipelines -> BOOLEAN]
    /\ physicalPipelineAlive \in [Pipelines -> BOOLEAN]
    /\ pipelineFormat \in [Pipelines -> DepthFormats]
    /\ recordingReferences \in SUBSET Pipelines
    /\ inFlightReferences \in SUBSET Pipelines
    /\ recordedWork \in BOOLEAN
    /\ inFlight \in BOOLEAN
    /\ renderFormat \in RenderStates
    /\ activePipeline \in {None} \cup Pipelines
    /\ boundPipelineForSlot \in [Slots -> {None} \cup Pipelines]
    /\ boundVertexBuffers \in [VertexSlots -> BOOLEAN]
    /\ indexBufferBound \in BOOLEAN
    /\ viewportSet \in BOOLEAN
    /\ scissorSet \in BOOLEAN
    /\ blendConstantsRequired \in BOOLEAN
    /\ blendConstantsSet \in BOOLEAN
    /\ stencilReferenceRequired \in BOOLEAN
    /\ stencilFacesSet \in SUBSET StencilFaces
    /\ drewWithIncompleteStencilFaces \in BOOLEAN
    /\ draws \in 0..MaxDraws
    /\ lastOutcome \in Outcomes

PipelinePhysicalLifetimeExact ==
    \A p \in Pipelines :
        physicalPipelineAlive[p] = (logicalPipelineAlive[p] \/ Retained(p))

\* Every created stencil-enabled pipeline targets a format carrying a stencil
\* plane (d24UnormS8Uint or d32FloatS8Uint).
StencilPipelinesHaveStencilPlane ==
    \A p \in Pipelines :
        (physicalPipelineAlive[p] /\ PipelineStencilEnabled(p)) =>
            FormatHasStencil(pipelineFormat[p])

\* Stencil-enabled draws require both front and back stencil references set
\* since the latest pipeline bind, and single-face updates require capability.
DrawnStencilPipelinesHaveBothFacesSet ==
    /\ ~drewWithIncompleteStencilFaces
    /\ (~independentStencilSupported =>
            stencilFacesSet \in {{}, StencilFaces})

ActivePipelineMatchesRendering ==
    activePipeline \in Pipelines =>
        /\ renderFormat = pipelineFormat[activePipeline]
        /\ activePipeline \in recordingReferences
        /\ recordedWork

SlotsScopedToActivePipeline ==
    \A s \in Slots :
        boundPipelineForSlot[s] # None => boundPipelineForSlot[s] = activePipeline

ClosedRenderingClearsGraphicsState ==
    renderFormat = ClosedRender =>
        /\ activePipeline = None
        /\ ~indexBufferBound
        /\ ~viewportSet
        /\ ~scissorSet
        /\ ~blendConstantsRequired
        /\ ~blendConstantsSet
        /\ ~stencilReferenceRequired
        /\ stencilFacesSet = {}
        /\ \A s \in Slots : boundPipelineForSlot[s] = None
        /\ \A v \in VertexSlots : ~boundVertexBuffers[v]

SubmittedStateSeparated ==
    /\ (recordingReferences # {} \/ draws > 0) => recordedWork
    /\ inFlight =>
        /\ renderFormat = ClosedRender
        /\ recordingReferences = {}
        /\ ~recordedWork
        /\ activePipeline = None
        /\ draws = 0

Safety ==
    /\ PipelinePhysicalLifetimeExact
    /\ StencilPipelinesHaveStencilPlane
    /\ DrawnStencilPipelinesHaveBothFacesSet
    /\ ActivePipelineMatchesRendering
    /\ SlotsScopedToActivePipeline
    /\ ClosedRenderingClearsGraphicsState
    /\ SubmittedStateSeparated

StepSafety ==
    [][
        /\ (lastOutcome' = "rejected" => coreVars' = coreVars)
        /\ (draws' > draws => GraphicsStateComplete(FALSE))
        /\ (independentStencilSupported' = independentStencilSupported)
    ]_vars

=============================================================================
