import Observer.Shutter

/-!
# 局員の位置から決まる矢印

撮れたかもしれない写真の集合を固定したとき、それを生む全ての法則を記述する。
鐘に触れる矢印と、ある鐘を挟んで違いを見せられる矢印は消せない。
その推移的閉包が、同じ全日記を持つ世界のうち最小のものになる。
-/

namespace Observer.Shutter

variable {E : Type} {p q : World E} {o d : Photo E} {t x y : E}

private theorem wide (p : World E) (t : E) : Frame p t (fun z => ¬p t z) := by
  refine ⟨fun _ _ xy hy tx => hy (p.trans tx xy), fun h => h (p.refl t), ?_⟩
  rintro x y xy (hy | rfl)
  · exact .inl (fun tx => hy (p.trans tx xy))
  · by_cases tx : p y x
    · exact .inr (p.anti xy tx)
    · exact .inl tx

/-- 鐘 t に必要なものに、y を起こすための全てを加えてから撮る。 -/
private def includePast (p : World E) (t y : E) : Photo E := fun x => past p t x ∨ p x y

private theorem with_event (notAfter : ¬p t y) : Frame p t (includePast p t y) := by
  have small := before_clock p t
  constructor
  · rintro x z xz (hz | zy)
    · exact .inl (small.earlier xz hz)
    · exact .inr (p.trans xz zy)
  · rintro (h | h)
    · exact small.fresh h
    · exact notAfter h
  · rintro x z xz ((h | zy) | rfl)
    · exact .inl (.inl (small.earlier xz h))
    · exact .inl (.inr (p.trans xz zy))
    · exact (small.later xz (.inr rfl)).imp_left Or.inl

theorem Same.to_clock (same : Same o p q) (ht : o t) (xt : p x t) : q x t := by
  have frame := (same t ht _).mpr (before_clock q t)
  rcases frame.later xt (.inr rfl) with h | e
  · exact h.1
  · exact e ▸ q.refl x

theorem Same.from_clock (same : Same o p q) (ht : o t) (ty : p t y) : q t y := by
  have frame := (same t ht _).mpr (wide q t)
  exact Classical.byContradiction fun miss => frame.fresh (frame.earlier ty miss)

/-- x → y が片方の街にしかないなら、どの鐘も、もう一方の街で
    x の後に鳴るか y の前に鳴るかのいずれかである。 -/
theorem Same.disputed (same : Same o p q) (xy : p x y) (no : ¬q x y) (ht : o t) :
    q x t ∨ q t y := by
  by_cases ty : q t y
  · exact .inr ty
  have frame := (same t ht _).mpr (with_event ty)
  exact .inl ((frame.earlier xy (.inr (q.refl y))).resolve_right no).1

def visible (o : Photo E) (p : World E) : Relation E := fun x y =>
  p x y ∧ (x = y ∨ o x ∨ o y ∨ ∃ t, o t ∧ ¬p x t ∧ ¬p t y)

def core (o : Photo E) (p : World E) : World E where
  rel x y := ∀ r : Relation E, Chains r → Inside (visible o p) r → r x y
  refl x := fun _ _ h => h ⟨p.refl x, .inl rfl⟩
  trans xy yz := fun r chain h => chain (xy r chain h) (yz r chain h)
  anti xy yx := p.anti (xy p (fun _ _ _ a b => p.trans a b) (fun _ _ h => h.1))
    (yx p (fun _ _ _ a b => p.trans a b) (fun _ _ h => h.1))

theorem core_inside : Inside (core o p) p :=
  fun _ _ h => h p (fun _ _ _ a b => p.trans a b) (fun _ _ e => e.1)

theorem direct : Inside (visible o p) (core o p) :=
  fun _ _ e _ _ h => h e

theorem Same.lower (same : Same o p q) : Inside (core o p) q := by
  intro x y xy
  apply xy q (fun _ _ _ a b => q.trans a b)
  rintro a b ⟨ab, eq | ha | hb | ⟨t, ht, at', tb⟩⟩
  · exact eq ▸ q.refl a
  · exact same.from_clock ha ab
  · exact same.to_clock hb ab
  · apply Classical.byContradiction
    intro no
    rcases same.disputed ab no ht with before | after'
    · exact at' (same.swap.to_clock ht before)
    · exact tb (same.swap.from_clock ht after')

def ceiling (o : Photo E) (p : World E) : Relation E := fun x y =>
  ∀ t, o t → ∀ d, Frame p t d → (d y → d x) ∧ (after d t y → after d t x)

theorem ceiling_chain : Chains (ceiling o p) :=
  fun _ _ _ xy yz t ht d h =>
    ⟨(xy t ht d h).1 ∘ (yz t ht d h).1, (xy t ht d h).2 ∘ (yz t ht d h).2⟩

theorem under_ceiling : Inside p (ceiling o p) :=
  fun _ _ xy _ _ _ h => ⟨h.earlier xy, h.later xy⟩

private theorem enough (low : Inside (core o p) q) (ht : o t)
    (h : Frame q t d) : Frame p t d := by
  have contact : ∀ ⦃x⦄, p x t → q x t :=
    fun _ xt => low (direct ⟨xt, .inr (.inr (.inl ht))⟩)
  have earlier : Cut p d := by
    intro x y xy dy
    have no : ¬p t y := fun ty =>
      h.fresh (h.earlier (low (direct ⟨ty, .inr (.inl ht)⟩)) dy)
    by_cases xt : p x t
    · have ne : x ≠ t := fun e => no (e ▸ xy)
      exact (h.later (contact xt) (.inr rfl)).resolve_right ne
    · exact h.earlier (low (direct ⟨xy, .inr (.inr (.inr ⟨t, ht, xt, no⟩))⟩)) dy
  refine ⟨earlier, h.fresh, ?_⟩
  rintro x y xy (dy | rfl)
  · exact .inl (earlier xy dy)
  · exact h.later (contact xy) (.inr rfl)

/-- 日記の全体が同一であるための、法則への必要十分条件。 -/
theorem interval :
    Same o p q ↔ Inside (core o p) q ∧ Inside q (ceiling o p) := by
  constructor
  · intro same
    exact ⟨same.lower, fun _ _ xy t ht d h => under_ceiling xy t ht d ((same t ht d).mp h)⟩
  · rintro ⟨low, high⟩ t ht d
    exact ⟨fun h => ⟨fun _ _ xy => (high xy t ht d h).1, h.fresh,
      fun _ _ xy => (high xy t ht d h).2⟩, enough low ht⟩

theorem same_core : Same o p (core o p) :=
  interval.mpr ⟨fun _ _ h => h, core_inside.trans under_ceiling⟩

theorem determined :
    (∀ q : World E, Same o p q → q x y) ↔ core o p x y :=
  ⟨fun h => h _ same_core, fun h _ same => same.lower h⟩

/-- 候補に残る矢印を、写真を列挙せずに調べる式。 -/
theorem ceiling_iff :
    ceiling o p x y ↔ p x y ∨ ∀ t, o t → past p t x ∨ (p t y ∧ t ≠ y) := by
  constructor
  · intro h
    by_cases xy : p x y
    · exact .inl xy
    right
    intro t ht
    by_cases ty : p t y
    · right
      refine ⟨ty, fun eq => ?_⟩
      have atClock := (h t ht _ (before_clock p t)).2 (.inr eq.symm)
      apply xy
      rcases atClock with a | e
      · exact eq ▸ a.1
      · exact (e.trans eq) ▸ p.refl x
    · exact .inl (((h t ht _ (with_event ty)).1 (.inr (p.refl y))).resolve_right xy)
  · rintro (xy | gap) t ht d f
    · exact under_ceiling xy t ht d f
    rcases gap t ht with ⟨xt, ne⟩ | ⟨ty, ne⟩
    · have dx := (f.later xt (.inr rfl)).resolve_right ne
      exact ⟨fun _ => dx, fun _ => .inl dx⟩
    · have no : ¬d y := fun dy => f.fresh (f.earlier ty dy)
      exact ⟨fun dy => (no dy).elim, fun dy => (ne (dy.resolve_left no).symm).elim⟩

private theorem exposed (h : visible o p x y) (back : ceiling o p y x) : x = y := by
  obtain ⟨xy, why⟩ := h
  rcases ceiling_iff.mp back with yx | all
  · exact p.anti xy yx
  rcases why with eq | hx | hy | ⟨t, ht, xt, ty⟩
  · exact eq
  · rcases all x hx with before | after'
    · exact p.anti xy before.1
    · exact (after'.2 rfl).elim
  · rcases all y hy with before | after'
    · exact (before.2 rfl).elim
    · exact p.anti xy after'.1
  · rcases all t ht with before | after'
    · exact (xt (p.trans xy before.1)).elim
    · exact (ty (p.trans after'.1 xy)).elim

private theorem separate (h : core o p x y) (back : ceiling o p y x) : x = y := by
  let r : Relation E := fun a b => p a b ∧ (ceiling o p b a → a = b)
  have chain : Chains r := by
    intro a b c ab bc
    exact ⟨p.trans ab.1 bc.1, fun hca =>
      (ab.2 (ceiling_chain (under_ceiling bc.1) hca)).trans
        (bc.2 (ceiling_chain hca (under_ceiling ab.1)))⟩
  exact (h r chain (fun _ _ e => ⟨e.1, exposed e⟩)).2 back

/-- 上限は半順序とは限らないが、個々の矢印には必ずそれを持つ証人がある。 -/
theorem admissible :
    (∃ q : World E, Same o p q ∧ q x y) ↔ ceiling o p x y := by
  constructor
  · rintro ⟨q, same, xy⟩
    exact (interval.mp same).2 xy
  · intro xy
    by_cases eq : x = y
    · exact ⟨p, Same.self _ _, eq ▸ p.refl x⟩
    have nb : ¬core o p y x := fun back => eq (separate back xy).symm
    obtain ⟨l, u, yes⟩ := (core o p).link_sandwich ceiling_chain
      (core_inside.trans under_ceiling) nb xy
    exact ⟨_, interval.mpr ⟨l, u⟩, yes⟩

end Observer.Shutter
