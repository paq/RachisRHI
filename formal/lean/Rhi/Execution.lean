import Rhi.Trace

namespace Rhi.Trace

variable {P : Type}

/-- Histories built from the empty device, with only backward references. -/
inductive Generated : {P : Type} → Trace P → Prop where
  | empty : Generated Trace.empty
  | submit {P : Type} {t : Trace P} (prev : Generated t) (q : Queue) (waits : List P) :
      Generated (t.submit q waits)

/-- A logical completion step retires one fresh point whose strict predecessors
    have already retired. Other queues may remain idle. -/
inductive Reaches (t : Trace P) : (P → Prop) → Prop where
  | idle : t.Reaches (fun _ => False)
  | complete {done : P → Prop} (x : P) (prev : t.Reaches done) (fresh : ¬done x)
      (ready : ∀ y, t.before y x → y ≠ x → done y) :
      t.Reaches (fun y => y = x ∨ done y)

variable {t : Trace P} {done : P → Prop}

theorem Reaches.closed (run : t.Reaches done) : t.Closed done := by
  induction run with
  | idle => exact fun _ _ _ h => h.elim
  | complete x _ _ ready ih =>
    intro a b hab hb
    rcases hb with rfl | old
    · by_cases eq : a = b
      · exact .inl eq
      · exact .inr (ready a hab eq)
    · exact .inr (ih a b hab old)

private def pending (d : P → Prop) : Option P → Prop
  | none => False
  | some x => d x

/-- An old execution can be replayed with the new point pending. -/
private theorem replay (run : t.Reaches done) (q : Queue) (ws : List P) :
    (t.submit q ws).Reaches (pending done) := by
  induction run with
  | idle =>
    have eq : pending (P := P) (fun _ => False) = fun _ => False := by
      funext x; cases x <;> rfl
    rw [eq]
    exact .idle
  | @complete d x _ fresh ready ih =>
    have eq : pending (fun y => y = x ∨ d y) = (fun y => y = some x ∨ pending d y) := by
      funext y; cases y <;> simp [pending]
    rw [eq]
    apply Reaches.complete (some x) ih fresh
    intro y hy ne
    cases y with
    | none => contradiction
    | some y => exact ready y hy (fun he => ne (congrArg some he))

/-- Every closed cut is attainable. Replay its old part, then retire the last
    submitted point exactly when the cut includes it. -/
theorem Generated.reaches_iff (ht : t.Generated) (d : P → Prop) :
    t.Reaches d ↔ t.Closed d := by
  refine ⟨Reaches.closed, ?_⟩
  induction ht with
  | empty =>
    intro _
    have eq : d = (fun _ => False) := by funext x; cases x
    rw [eq]
    exact .idle
  | @submit P t _ q ws ih =>
    intro hc
    let old := fun x => d (some x)
    have run := replay (ih old ((t.closed_submit_iff.mp hc).1)) q ws
    by_cases hn : d none
    · have ready : ∀ y, (t.submit q ws).before y none → y ≠ none → pending old y := by
        intro y hy ne
        cases y with
        | none => contradiction
        | some y => exact hc _ _ hy hn
      have eq : d = (fun y => y = none ∨ pending old y) := by
        funext y; cases y <;> simp [pending, old, hn]
      rw [eq]
      exact .complete none run (fun h => h) ready
    · have eq : d = pending old := by
        funext y; cases y <;> simp [pending, old, hn]
      rw [eq]
      exact run

theorem Generated.sameCuts_iff {u : Trace P} (ht : t.Generated) (hu : u.Generated) :
    t.SameCuts u ↔ ∀ d, t.Reaches d ↔ u.Reaches d := by
  simp only [SameCuts, ht.reaches_iff, hu.reaches_iff]

end Rhi.Trace
