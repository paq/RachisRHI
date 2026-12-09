-------------------- MODULE MetalFoldedArgumentResidency --------------------
(***************************************************************************)
(* Metal 4 direct vs folded argument-buffer residency sets, era retention, *)
(* and folded contents-mutex locking from residency fold through commit.   *)
(*                                                                         *)
(* Native correspondence:                                                  *)
(*   - src/Metal/MetalCommand.mm (metalRetainBindingSetResidency,          *)
(*     metalReserveBindingSetResidency, metalFoldArgumentResidency,        *)
(*     reserveMetalFoldedArgumentLocks,                                    *)
(*     rollBackInjectedMetalSubmitCloseFailure, submitMetalQueue)          *)
(*   - src/Metal/MetalBindings.mm (metalPublishArgumentBuffer,             *)
(*     metalWriteElementsInPlace, retainMetalBindingSetElements)           *)
(*   - src/Metal/MetalEncoding.mm (metalRetainBoundBindingSets)            *)
(*                                                                         *)
(* Contract modeled:                                                       *)
(*   - A Metal 4 command buffer attaches per-set argument-buffer           *)
(*     MTLResidencySets directly up to DirectResidencyCap = 1; any         *)
(*     additional bound variable-count sets overflow into                  *)
(*     foldedArgumentContents and fold their residentElements into the     *)
(*     command buffer's own residency set at submission time.              *)
(*   - HoldFoldLockUntilCommit (TRUE in the design) holds contents->mutex  *)
(*     on every folded argument buffer from metalFoldArgumentResidency     *)
(*     through MTL4CommandQueue commit so concurrent in-place writes       *)
(*     cannot publish an unfolded allocation before commit.                *)
(*   - ReleaseFoldLockOnCloseFailure (TRUE in the design) clears held      *)
(*     folded locks when pre-commit close/submission rollback aborts.      *)
(*                                                                         *)
(* Trusted boundary / abstracted away:                                     *)
(*   - Metal driver MTLResidencySet paging and GPU shader execution.       *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS
    HoldFoldLockUntilCommit,
    ReleaseFoldLockOnCloseFailure

ASSUME {HoldFoldLockUntilCommit, ReleaseFoldLockOnCloseFailure} \subseteq BOOLEAN

Sets == {0, 1}
Resources == {1, 2}
DirectResidencyCap == 1
Phases == {"idle", "recording", "folded", "committed"}
Outcomes == {"none", "accepted", "rejected"}

VARIABLES
    cmdPhase,               \* Phases
    boundSets,              \* SUBSET Sets bound on the command buffer
    directResidencySets,    \* SUBSET Sets attached via useResidencySet
    foldedSets,             \* SUBSET Sets queued in foldedArgumentContents
    setElement,             \* [Sets -> Resources] live argument-buffer word
    setResidency,           \* [Sets -> SUBSET Resources] per-set MTLResidencySet
    cmdOwnResidency,        \* SUBSET Resources folded into command residency set
    committedSnapshot,      \* [Sets -> Resources] element visible at commit
    committedResidency,     \* [Sets -> SUBSET Resources] residency active at commit
    foldLockHeld,           \* [Sets -> BOOLEAN] contents->mutex held by submit
    eraRetained,            \* SUBSET Resources retained by MetalArgumentEra
    resLogical,             \* [Resources -> BOOLEAN]
    resPhysical,            \* [Resources -> BOOLEAN]
    lastOutcome             \* Outcomes

coreVars == <<
    cmdPhase, boundSets, directResidencySets, foldedSets, setElement,
    setResidency, cmdOwnResidency, committedSnapshot, committedResidency,
    foldLockHeld, eraRetained, resLogical, resPhysical
>>

vars == <<
    cmdPhase, boundSets, directResidencySets, foldedSets, setElement,
    setResidency, cmdOwnResidency, committedSnapshot, committedResidency,
    foldLockHeld, eraRetained, resLogical, resPhysical, lastOutcome
>>

NextResPhysical(rLog, sElem, phase, era) ==
    [r \in Resources |->
        \/ rLog[r]
        \/ (\E s \in Sets : sElem[s] = r)
        \/ (phase # "idle" /\ r \in era)]

EffectiveResidencyAtCommit ==
    [s \in Sets |->
        IF s \in directResidencySets
        THEN setResidency[s]
        ELSE IF s \in foldedSets
             THEN cmdOwnResidency
             ELSE {}]

TypeOK ==
    /\ cmdPhase \in Phases
    /\ boundSets \subseteq Sets
    /\ directResidencySets \subseteq Sets
    /\ foldedSets \subseteq Sets
    /\ setElement \in [Sets -> Resources]
    /\ setResidency \in [Sets -> SUBSET Resources]
    /\ cmdOwnResidency \subseteq Resources
    /\ committedSnapshot \in [Sets -> Resources]
    /\ committedResidency \in [Sets -> SUBSET Resources]
    /\ foldLockHeld \in [Sets -> BOOLEAN]
    /\ eraRetained \subseteq Resources
    /\ resLogical \in [Resources -> BOOLEAN]
    /\ resPhysical \in [Resources -> BOOLEAN]
    /\ lastOutcome \in Outcomes

Init ==
    /\ cmdPhase = "idle"
    /\ boundSets = {}
    /\ directResidencySets = {}
    /\ foldedSets = {}
    /\ setElement = [s \in Sets |-> 1]
    /\ setResidency = [s \in Sets |-> {1}]
    /\ cmdOwnResidency = {}
    /\ committedSnapshot = [s \in Sets |-> 1]
    /\ committedResidency = [s \in Sets |-> {}]
    /\ foldLockHeld = [s \in Sets |-> FALSE]
    /\ eraRetained = {}
    /\ resLogical = [r \in Resources |-> TRUE]
    /\ resPhysical = [r \in Resources |-> TRUE]
    /\ lastOutcome = "none"

Acquire ==
    /\ cmdPhase = "idle"
    /\ \A s \in Sets : ~foldLockHeld[s]
    /\ cmdPhase' = "recording"
    /\ boundSets' = {}
    /\ directResidencySets' = {}
    /\ foldedSets' = {}
    /\ cmdOwnResidency' = {}
    /\ committedResidency' = [s \in Sets |-> {}]
    /\ eraRetained' = {}
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        setElement, setResidency, committedSnapshot, foldLockHeld,
        resLogical, resPhysical
       >>

BindSet(s) ==
    /\ cmdPhase = "recording"
    /\ s \notin boundSets
    /\ boundSets' = boundSets \cup {s}
    /\ IF Cardinality(directResidencySets) < DirectResidencyCap
       THEN /\ directResidencySets' = directResidencySets \cup {s}
            /\ UNCHANGED foldedSets
       ELSE /\ foldedSets' = foldedSets \cup {s}
            /\ UNCHANGED directResidencySets
    /\ eraRetained' = eraRetained \cup {setElement[s]}
    /\ lastOutcome' = "accepted"
    /\ UNCHANGED <<
        cmdPhase, setElement, setResidency, cmdOwnResidency,
        committedSnapshot, committedResidency, foldLockHeld,
        resLogical, resPhysical
       >>

AttemptInPlaceWrite(s, r) ==
    IF resLogical[r] /\ ~foldLockHeld[s]
    THEN LET nextElem == [setElement EXCEPT ![s] = r]
             nextEra ==
                 IF cmdPhase # "idle" /\ s \in boundSets
                 THEN eraRetained \cup {setElement[s], r}
                 ELSE eraRetained
         IN /\ setElement' = nextElem
            /\ setResidency' = [setResidency EXCEPT ![s] = {r}]
            /\ eraRetained' = nextEra
            /\ resPhysical' = NextResPhysical(resLogical, nextElem, cmdPhase, nextEra)
            /\ lastOutcome' = "accepted"
            /\ UNCHANGED <<
                cmdPhase, boundSets, directResidencySets, foldedSets,
                cmdOwnResidency, committedSnapshot, committedResidency,
                foldLockHeld, resLogical
               >>
    ELSE /\ lastOutcome' = "rejected"
         /\ UNCHANGED coreVars

SubmitFold ==
    /\ cmdPhase = "recording"
    /\ boundSets # {}
    /\ \A s \in Sets : ~foldLockHeld[s]
    /\ cmdPhase' = "folded"
    /\ cmdOwnResidency' = {setElement[s] : s \in foldedSets}
    /\ foldLockHeld' =
         [s \in Sets |->
             IF HoldFoldLockUntilCommit THEN (s \in foldedSets) ELSE FALSE]
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        boundSets, directResidencySets, foldedSets, setElement,
        setResidency, committedSnapshot, committedResidency,
        eraRetained, resLogical, resPhysical
       >>

SubmitCommit ==
    /\ cmdPhase = "folded"
    /\ cmdPhase' = "committed"
    /\ committedSnapshot' = setElement
    /\ committedResidency' = EffectiveResidencyAtCommit
    /\ foldLockHeld' = [s \in Sets |-> FALSE]
    /\ lastOutcome' = "accepted"
    /\ UNCHANGED <<
        boundSets, directResidencySets, foldedSets, setElement,
        setResidency, cmdOwnResidency, eraRetained, resLogical, resPhysical
       >>

SubmitCloseFailure ==
    /\ cmdPhase = "folded"
    /\ cmdPhase' = "idle"
    /\ boundSets' = {}
    /\ directResidencySets' = {}
    /\ foldedSets' = {}
    /\ cmdOwnResidency' = {}
    /\ committedResidency' = [s \in Sets |-> {}]
    /\ eraRetained' = {}
    /\ foldLockHeld' =
         IF ReleaseFoldLockOnCloseFailure
         THEN [s \in Sets |-> FALSE]
         ELSE foldLockHeld
    /\ resPhysical' = NextResPhysical(resLogical, setElement, "idle", {})
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<setElement, setResidency, committedSnapshot, resLogical>>

CompleteOrAbandon ==
    /\ cmdPhase \in {"recording", "committed"}
    /\ cmdPhase' = "idle"
    /\ boundSets' = {}
    /\ directResidencySets' = {}
    /\ foldedSets' = {}
    /\ cmdOwnResidency' = {}
    /\ committedResidency' = [s \in Sets |-> {}]
    /\ eraRetained' = {}
    /\ resPhysical' = NextResPhysical(resLogical, setElement, "idle", {})
    /\ lastOutcome' = "none"
    /\ UNCHANGED <<
        setElement, setResidency, committedSnapshot, foldLockHeld, resLogical
       >>

DestroyResource(r) ==
    /\ resLogical[r]
    /\ LET nextLog == [resLogical EXCEPT ![r] = FALSE]
       IN /\ resLogical' = nextLog
          /\ resPhysical' = NextResPhysical(nextLog, setElement, cmdPhase, eraRetained)
          /\ lastOutcome' = "none"
          /\ UNCHANGED <<
              cmdPhase, boundSets, directResidencySets, foldedSets,
              setElement, setResidency, cmdOwnResidency, committedSnapshot,
              committedResidency, foldLockHeld, eraRetained
             >>

Next ==
    \/ Acquire
    \/ \E s \in Sets : BindSet(s)
    \/ \E s \in Sets, r \in Resources : AttemptInPlaceWrite(s, r)
    \/ SubmitFold
    \/ SubmitCommit
    \/ SubmitCloseFailure
    \/ CompleteOrAbandon
    \/ \E r \in Resources : DestroyResource(r)

Spec == Init /\ [][Next]_vars

\* Every bound set's element visible at commit is resident in either the
\* directly attached per-set residency set or the command's folded residency.
CommittedCommandResidencyCoversElements ==
    cmdPhase = "committed" =>
        \A s \in boundSets :
            /\ committedSnapshot[s] \in committedResidency[s]
            /\ resPhysical[committedSnapshot[s]]

\* Folded contents mutexes are held only between residency fold and commit.
NonFoldedPhaseHoldsNoFoldLocks ==
    cmdPhase # "folded" => \A s \in Sets : ~foldLockHeld[s]

DirectResidencyWithinHardwareCap ==
    /\ Cardinality(directResidencySets) <= DirectResidencyCap
    /\ boundSets = (directResidencySets \cup foldedSets)
    /\ (directResidencySets \cap foldedSets) = {}

PhysicalLifetimeExact ==
    resPhysical = NextResPhysical(resLogical, setElement, cmdPhase, eraRetained)

Safety ==
    /\ CommittedCommandResidencyCoversElements
    /\ NonFoldedPhaseHoldsNoFoldLocks
    /\ DirectResidencyWithinHardwareCap
    /\ PhysicalLifetimeExact

StepSafety ==
    [][/\ (lastOutcome' = "rejected" => coreVars' = coreVars)
       /\ (\A s \in Sets : foldLockHeld[s] => setElement'[s] = setElement[s])]_vars
=============================================================================
