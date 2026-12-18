import Rhi.Completion

namespace Rhi

/-- A finite history of logical completions. Each point belongs to one queue.
    The type of points grows at each submit, so a future point cannot be waited on. -/
@[ext] structure Trace (P : Type) where
  points : List P
  queue : P → Queue
  value : P → Nat
  before : P → P → Bool
  issued : ∀ x, x ∈ points
  timeline : ∀ {x y}, queue x = queue y → value x ≤ value y → before x y
  trans : ∀ {x y z}, before x y → before y z → before x z

namespace Trace

def empty : Trace Empty where
  points := []
  queue := Empty.elim
  value := Empty.elim
  before := Empty.elim
  issued x := nomatch x
  timeline := by intro x; cases x
  trans := by intro x; cases x

variable {P : Type} (t : Trace P)

/-- What is already guaranteed when the target reaches the head of its queue? -/
def history (q : Queue) : History P where
  queue := t.queue
  value := t.value
  before := t.before
  target := q
  inherited x := t.points.any fun y => t.queue y == q && t.before x y
  timeline := t.timeline
  trans := t.trans
  own := by
    intro x hx
    exact List.any_eq_true.mpr ⟨x, t.issued x, Bool.and_eq_true_iff.mpr
      ⟨beq_iff_eq.mpr hx, t.timeline rfl (Nat.le_refl _)⟩⟩
  closed := by
    intro x y hxy hy
    obtain ⟨z, hz, he⟩ := List.any_eq_true.mp hy
    obtain ⟨hq, hyz⟩ := Bool.and_eq_true_iff.mp he
    exact List.any_eq_true.mpr ⟨z, hz, Bool.and_eq_true_iff.mpr ⟨hq, t.trans hxy hyz⟩⟩

def nextValue (q : Queue) : Nat :=
  (0 :: (t.points.filter fun p => t.queue p == q).map t.value).max (by simp) + 1

theorem lt_next {x : P} {q : Queue} (hq : t.queue x = q) : t.value x < t.nextValue q := by
  apply Nat.lt_succ_of_le
  apply List.le_max_of_mem
  exact List.mem_cons.mpr (.inr (List.mem_map.mpr
    ⟨x, List.mem_filter.mpr ⟨t.issued x, beq_iff_eq.mpr hq⟩, rfl⟩))

/-- none names the new point and some x names a previously issued point. -/
def submit (q : Queue) (waits : List P) : Trace (Option P) where
  points := none :: t.points.map some
  queue := fun | none => q | some x => t.queue x
  value := fun | none => t.nextValue q | some x => t.value x
  before := fun
    | none, none => true
    | none, some _ => false
    | some x, none => (t.history q).forced waits x
    | some x, some y => t.before x y
  issued := by
    intro x
    cases x with
    | none => exact List.mem_cons_self
    | some x => exact List.mem_cons.mpr (.inr (List.mem_map.mpr ⟨x, t.issued x, rfl⟩))
  timeline := by
    intro x y he hle
    cases x <;> cases y
    · rfl
    · exact (Nat.not_le_of_gt (t.lt_next he.symm) hle).elim
    · exact (t.history q).forced_iff.mpr (.inl ((t.history q).own he))
    · exact t.timeline he hle
  trans := by
    intro x y z hxy hyz
    cases x <;> cases y <;> cases z <;> simp_all only [Bool.false_eq_true]
    · exact ((t.history q).forced_cut waits).2 _ _ hxy hyz
    · exact t.trans hxy hyz

def Closed (done : P → Prop) : Prop :=
  ∀ x y, t.before x y → done y → done x

/-- The closure stored by submit encodes exactly the old dependencies, FIFO completion
    on the target queue and the explicitly listed waits. -/
theorem closed_submit_iff {q : Queue} {waits : List P} {done : Option P → Prop} :
    (t.submit q waits).Closed done ↔
      t.Closed (fun x => done (some x)) ∧
      (done none → (∀ x, t.queue x = q → done (some x)) ∧
        History.Ready (fun x => done (some x)) waits) := by
  let h := t.history q
  constructor
  · intro hc
    refine ⟨fun x y => hc (some x) (some y), fun hn => ⟨?_, ?_⟩⟩
    · exact fun x hx => hc (some x) none (h.forced_iff.mpr (.inl (h.own hx))) hn
    · exact fun x hx => hc (some x) none (h.forced_ready waits x hx) hn
  · rintro ⟨old, extra⟩ x y hxy hy
    cases x <;> cases y
    · exact hy
    · contradiction
    · obtain ⟨fifo, ready⟩ := extra hy
      apply h.forced_least (done := fun p => done (some p)) (waits := waits) _ ready hxy
      refine ⟨?_, old⟩
      intro x hx
      obtain ⟨y, _, he⟩ := List.any_eq_true.mp hx
      obtain ⟨hq, hbefore⟩ := Bool.and_eq_true_iff.mp he
      exact old x y hbefore (fifo y (eq_of_beq hq))
    · exact old _ _ hxy hy

def SameCuts (u : Trace P) : Prop :=
  ∀ done, t.Closed done ↔ u.Closed done

/-- To distinguish prefixes, leave the newest point unfinished on both sides. -/
theorem SameCuts.prefix_eq {t u : Trace P} {q : Queue} {a b : List P}
    (he : (t.submit q a).SameCuts (u.submit q b)) : t.SameCuts u := by
  intro done
  simpa [closed_submit_iff] using he (fun | none => False | some x => done x)

/-- Recover the order by probing the cut containing exactly the predecessors of y. -/
theorem SameCuts.order {t u : Trace P} (he : t.SameCuts u) : t.before = u.before := by
  have past (s : Trace P) (y : P) : s.Closed (fun x => s.before x y) :=
    fun _ _ hxy hy => s.trans hxy hy
  funext x y
  apply Bool.eq_iff_iff.mpr
  exact ⟨fun hxy => (he _).mpr (past u y) x y hxy (u.timeline rfl (Nat.le_refl _)),
         fun hxy => (he _).mp (past t y) x y hxy (t.timeline rfl (Nat.le_refl _))⟩

theorem SameCuts.submit_eq {t : Trace P} {q : Queue} {a b : List P}
    (he : (t.submit q a).SameCuts (t.submit q b)) : t.submit q a = t.submit q b :=
  Trace.ext rfl rfl rfl he.order

theorem submit_eq_iff {q : Queue} {a b : List P} :
    t.submit q a = t.submit q b ↔ (t.history q).Equivalent a b := by
  let h := t.history q
  constructor
  · intro he
    have same (x : P) : h.forced a x = h.forced b x :=
      congrArg (fun s => s.before (some x) none) he
    apply h.equivalent_iff.mpr
    exact ⟨fun x hx => (same x) ▸ h.forced_ready a x hx,
           fun x hx => (same x).symm ▸ h.forced_ready b x hx⟩
  · intro eq
    apply Trace.ext <;> try rfl
    funext x y
    cases x <;> cases y <;> try rfl
    apply Bool.eq_iff_iff.mpr
    exact ⟨h.forced_least (h.forced_cut b) ((eq _ (h.forced_cut b)).mpr (h.forced_ready b)),
           h.forced_least (h.forced_cut a) ((eq _ (h.forced_cut a)).mp (h.forced_ready a))⟩

end Trace
end Rhi
