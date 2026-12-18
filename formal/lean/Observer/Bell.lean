import Observer.Extra

/-!
# 一つの鐘、三通の手紙

A の到着 → 鐘 → B の到着。C だけは鐘のどちら側にも来られる。
A → C と C → B はそれぞれ独立に選べる。どの街でも鐘の直前にあるのは
A だけか A と C。ところが前の隙間と後の隙間で、別々の矢印の有無が分かる。
-/

namespace Observer.Shutter.Bell

inductive Event where
  | a | bell | b | c
  deriving DecidableEq, Repr

open Event
theorem small : Small Event :=
  ⟨[a, bell, b, c], fun x => by cases x <;> simp⟩

def clock : Photo Event := fun t => t = bell
def early : Photo Event := fun _ => False

private def depends (i j : Bool) : Relation Event
  | .a, .bell | .a, .b | .bell, .b => True
  | .a, .c => i = true
  | .c, .b => j = true
  | x, y => x = y

def city (i j : Bool) : World Event where
  rel := depends i j
  refl x := by cases x <;> simp [depends]
  trans := by
    intro x y z
    cases x <;> cases y <;> cases z <;> simp [depends]
  anti := by
    intro x y
    cases x <;> cases y <;> simp [depends]

def base := city false false

theorem photo (i j : Bool) (d : Photo Event) :
    Frame (city i j) bell d ↔ d a ∧ ¬d bell ∧ ¬d b := by
  constructor
  · intro h
    exact ⟨(h.later (x := a) (y := bell) trivial (.inr rfl)).resolve_right (by decide),
      h.fresh, fun hb => h.fresh (h.earlier (y := b) trivial hb)⟩
  · rintro ⟨ha, ht, hb⟩
    refine ⟨?_, ht, ?_⟩
    · intro x y
      cases x <;> cases y <;> simp [city, depends, ha, ht, hb]
    · intro x y
      cases x <;> cases y <;> simp [city, depends, after, ha, ht, hb]

theorem indistinguishable (i j : Bool) : Same clock base (city i j) := by
  intro t ht d
  rw [show t = bell from ht]
  exact (photo false false d).trans (photo i j d).symm

theorem four (q : World Event) : Same clock base q ↔ ∃ i j, q = city i j := by
  classical
  constructor
  · intro same
    have ht : clock bell := rfl
    have at' : q a bell := same.to_clock ht (show base a bell from trivial)
    have tb : q bell b := same.from_clock ht (show base bell b from trivial)
    have ab := q.trans at' tb
    have nt (x) (h : ¬base x bell) : ¬q x bell := fun xt => h (same.swap.to_clock ht xt)
    have tn (x) (h : ¬base bell x) : ¬q bell x := fun tx => h (same.swap.from_clock ht tx)
    have ta := tn a (by simp [base, city, depends])
    have bt := nt b (by simp [base, city, depends])
    have ct := nt c (by simp [base, city, depends])
    have tc := tn c (by simp [base, city, depends])
    have ba : ¬q b a := fun h => bt (q.trans h at')
    have bc : ¬q b c := fun h => tc (q.trans tb h)
    have ca : ¬q c a := fun h => ct (q.trans h at')
    refine ⟨decide (q a c), decide (q c b), World.ext ?_⟩
    funext x y
    cases x <;> cases y <;>
      simp [city, depends, q.refl, at', tb, ab, ta, bt, ct, tc, ba, bc, ca]
  · rintro ⟨i,j,rfl⟩
    exact indistinguishable i j

private theorem early_c : address clock base c = early := by
  funext t
  cases t <;> simp [address, gap, clock, base, city, depends, early]

private theorem late_b : address clock base b = clock := by
  funext t
  cases t <;> simp [address, gap, clock, base, city, depends]

theorem two_gaps (G : Collection Event) :
    (∀ q, SameWith clock G base q → base = q) ↔ G early ∧ G clock := by
  rw [exact_gaps small]
  constructor
  · intro all
    constructor
    · apply all
      apply critical_iff.mpr
      refine ⟨city true false, indistinguishable _ _, fun h => ?_⟩
      have r := (same_at_iff (Same.self _ _) (indistinguishable true false)).mp h c early_c a
      simp [base, city, depends] at r
    · apply all
      apply critical_iff.mpr
      refine ⟨city false true, indistinguishable _ _, fun h => ?_⟩
      have r := (same_at_iff (Same.self _ _) (indistinguishable false true)).mp h b late_b c
      simp [base, city, depends] at r
  · rintro ⟨before, later⟩ g ⟨_, y, rfl, _⟩
    have pos : address clock base y = early ∨ address clock base y = clock := by
      by_cases hy : base bell y
      · right
        funext t
        simp [address, gap, clock]
        exact fun e => e.symm ▸ hy
      · left
        funext t
        simp [address, gap, clock, early]
        exact fun e => e.symm ▸ hy
    rcases pos with h | h
    · rwa [h]
    · rwa [h]

end Observer.Shutter.Bell
