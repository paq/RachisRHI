import Std

namespace Rhi

inductive Queue where
  | graphics | compute | copy
  deriving DecidableEq, Repr

/-- One pending submit. P ranges over previously issued points of one device.
    before x y includes equality. inherited includes the target queue's previous work
    and everything it already waits for. -/
structure History (P : Type) where
  queue : P → Queue
  value : P → Nat
  before : P → P → Bool
  target : Queue
  inherited : P → Bool
  timeline : ∀ {x y}, queue x = queue y → value x ≤ value y → before x y
  trans : ∀ {x y z}, before x y → before y z → before x z
  own : ∀ {x}, queue x = target → inherited x
  closed : ∀ {x y}, before x y → inherited y → inherited x

namespace History

variable {P : Type} (h : History P)

/-- A possible set of completions with all earlier target-queue points retired. -/
def Cut (done : P → Prop) : Prop :=
  (∀ x, h.inherited x → done x) ∧ (∀ x y, h.before x y → done y → done x)

def Ready (done : P → Prop) (waits : List P) : Prop :=
  ∀ x ∈ waits, done x

def Equivalent (a b : List P) : Prop :=
  ∀ done, h.Cut done → (Ready done a ↔ Ready done b)

/-- The least cut in which every wait has completed. -/
def forced (waits : List P) (x : P) : Bool :=
  h.inherited x || waits.any (h.before x)

theorem forced_iff {waits : List P} {x : P} :
    h.forced waits x ↔ h.inherited x ∨ ∃ y ∈ waits, h.before x y := by
  simp [forced]

theorem forced_cut (waits : List P) : h.Cut (fun x => h.forced waits x) := by
  constructor
  · exact fun _ hx => h.forced_iff.mpr (.inl hx)
  · intro x y hxy hy
    apply h.forced_iff.mpr
    rcases h.forced_iff.mp hy with hi | ⟨z, hz, hyz⟩
    · exact .inl (h.closed hxy hi)
    · exact .inr ⟨z, hz, h.trans hxy hyz⟩

theorem forced_ready (waits : List P) : Ready (fun x => h.forced waits x) waits :=
  fun x hx => h.forced_iff.mpr (.inr ⟨x, hx, h.timeline rfl (Nat.le_refl _)⟩)

theorem forced_least {done : P → Prop} {waits : List P} (cut : h.Cut done)
    (ready : Ready done waits) {x : P} (hx : h.forced waits x) : done x := by
  rcases h.forced_iff.mp hx with hi | ⟨y, hy, hxy⟩
  · exact cut.1 x hi
  · exact cut.2 x y hxy (ready y hy)

/-- One missed point gives a separating cut. No enumeration of schedules is needed. -/
theorem equivalent_iff {a b : List P} :
    h.Equivalent a b ↔ (∀ x ∈ a, h.forced b x) ∧ (∀ x ∈ b, h.forced a x) := by
  constructor
  · intro he
    exact ⟨(he _ (h.forced_cut b)).mpr (h.forced_ready b),
           (he _ (h.forced_cut a)).mp (h.forced_ready a)⟩
  · rintro ⟨ha, hb⟩ done cut
    exact ⟨fun r x hx => h.forced_least cut r (hb x hx),
           fun r x hx => h.forced_least cut r (ha x hx)⟩

def sameCompletion (a b : List P) : Bool :=
  a.all (h.forced b) && b.all (h.forced a)

theorem sameCompletion_iff {a b : List P} : h.sameCompletion a b ↔ h.Equivalent a b := by
  simp only [sameCompletion, Bool.and_eq_true_iff, List.all_eq_true, h.equivalent_iff]

/-- Each inner list offers alternative timeline thresholds for one resource.
    A threshold on the target queue needs no explicit wait. -/
def Accepts (checks : List (List P)) (waits : List P) : Prop :=
  ∀ clause ∈ checks, ∃ d ∈ clause, h.queue d = h.target ∨
    ∃ w ∈ waits, h.queue w = h.queue d ∧ h.value d ≤ h.value w

def admits (checks : List (List P)) (waits : List P) : Bool :=
  checks.all fun clause => clause.any fun d =>
    h.queue d == h.target || waits.any fun w =>
      h.queue w == h.queue d && decide (h.value d ≤ h.value w)

theorem admits_iff {checks : List (List P)} {waits : List P} :
    h.admits checks waits ↔ h.Accepts checks waits := by
  simp [admits, Accepts]

/-- The caller chooses the pool of permitted waits. Setting pool = original
    restricts the search to points already listed. Order and repetition are immaterial. -/
def Valid (original pool : List P) (checks : List (List P)) (waits : List P) : Prop :=
  waits ⊆ pool ∧ h.Equivalent original waits ∧ h.Accepts checks waits

end History
end Rhi
