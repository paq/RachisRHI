import Std

/-!
# 街の法則と一晩の出来事

P a b は「b が起きるには a が必要」を表す。P は反射的な半順序。
一晩の実行は P を含む全順序。a が先に起きても P a b とは限らない。
-/

namespace Observer

abbrev Relation (E : Type) := E → E → Prop
abbrev Photo (E : Type) := E → Prop
def Small (E : Type) := ∃ xs : List E, ∀ x, x ∈ xs

@[ext] structure World (E : Type) where
  rel : Relation E
  refl : ∀ x, rel x x
  trans : ∀ {x y z}, rel x y → rel y z → rel x z
  anti : ∀ {x y}, rel x y → rel y x → x = y

instance {E : Type} : CoeFun (World E) (fun _ => Relation E) := ⟨World.rel⟩

variable {E : Type}

def Inside (r s : Relation E) : Prop := ∀ ⦃x y⦄, r x y → s x y
def Linear (r : Relation E) : Prop := ∀ x y, r x y ∨ r y x
def Chains (r : Relation E) : Prop := ∀ ⦃x y z⦄, r x y → r y z → r x z
def Cut (r : Relation E) (d : Photo E) : Prop := ∀ ⦃x y⦄, r x y → d y → d x

theorem Inside.trans {r s t : Relation E} (rs : Inside r s) (st : Inside s t) :
    Inside r t := fun _ _ xy => st (rs xy)

def free (E : Type) : World E where
  rel := Eq
  refl _ := rfl
  trans := Eq.trans
  anti xy _ := xy

namespace World

variable (p : World E)

/-- 逆向きの道がない二点に、一本だけ矢印を足し、推移的に閉じる。 -/
def link (a b : E) (ok : ¬p b a) : World E where
  rel x y := p x y ∨ (p x a ∧ p b y)
  refl x := .inl (p.refl x)
  trans := by
    rintro x y z (xy | ⟨xa, by'⟩) (yz | ⟨ya, bz⟩)
    · exact .inl (p.trans xy yz)
    · exact .inr ⟨p.trans xy ya, bz⟩
    · exact .inr ⟨xa, p.trans by' yz⟩
    · exact (ok (p.trans by' ya)).elim
  anti := by
    rintro x y (xy | ⟨xa, by'⟩) (yx | ⟨ya, bx⟩)
    · exact p.anti xy yx
    · exact (ok (p.trans bx (p.trans xy ya))).elim
    · exact (ok (p.trans by' (p.trans yx xa))).elim
    · exact (ok (p.trans by' ya)).elim

theorem link_sandwich {u : Relation E} (cu : Chains u) (pu : Inside p u)
    {a b : E} (ok : ¬p b a) (ab : u a b) :
    Inside p (p.link a b ok) ∧ Inside (p.link a b ok) u ∧ p.link a b ok a b := by
  refine ⟨fun _ _ h => .inl h, ?_, .inr ⟨p.refl a, p.refl b⟩⟩
  rintro x y (h | ⟨xa, by'⟩)
  · exact pu h
  · exact cu (pu xa) (cu ab (pu by'))

private theorem compare_one {u : Relation E} (cu : Chains u) (lu : Linear u)
    (pu : Inside p u) (a b : E) :
    ∃ q : World E, Inside p q ∧ Inside q u ∧ (q a b ∨ q b a) := by
  by_cases ab : p a b
  · exact ⟨p, fun _ _ h => h, pu, .inl ab⟩
  by_cases ba : p b a
  · exact ⟨p, fun _ _ h => h, pu, .inr ba⟩
  rcases lu a b with h | h
  · obtain ⟨l, r, e⟩ := p.link_sandwich cu pu ba h
    exact ⟨_, l, r, .inl e⟩
  · obtain ⟨l, r, e⟩ := p.link_sandwich cu pu ab h
    exact ⟨_, l, r, .inr e⟩

private theorem compare_pairs {u : Relation E} (cu : Chains u) (lu : Linear u)
    (pu : Inside p u) (pairs : List (E × E)) :
    ∃ q : World E, Inside p q ∧ Inside q u ∧
      ∀ xy ∈ pairs, q xy.1 xy.2 ∨ q xy.2 xy.1 := by
  induction pairs with
  | nil => exact ⟨p, fun _ _ h => h, pu, by simp⟩
  | cons pair _ ih =>
    obtain ⟨q, pq, qu, old⟩ := ih
    obtain ⟨s, qs, su, new⟩ := q.compare_one cu lu qu pair.1 pair.2
    refine ⟨s, pq.trans qs, su, ?_⟩
    intro xy hxy
    rcases List.mem_cons.mp hxy with rfl | h
    · exact new
    · exact (old xy h).imp (fun h => qs h) (fun h => qs h)

/-- 既知の依存 P と、同時を許す時間順序 u の間で、一晩の実行を作る。 -/
theorem serialize (fin : Small E) {u : Relation E} (cu : Chains u) (lu : Linear u)
    (pu : Inside p u) : ∃ q : World E, Inside p q ∧ Inside q u ∧ Linear q := by
  obtain ⟨xs, all⟩ := fin
  obtain ⟨q, pq, qu, cmp⟩ := p.compare_pairs cu lu pu (xs.flatMap fun x => xs.map (x, ·))
  refine ⟨q, pq, qu, fun x y => cmp (x, y) ?_⟩
  exact List.mem_flatMap.mpr ⟨x, all x, List.mem_map.mpr ⟨y, all y, rfl⟩⟩

theorem extend (fin : Small E) : ∃ q : World E, Inside p q ∧ Linear q := by
  obtain ⟨q, pq, _, linear⟩ := p.serialize fin (u := fun _ _ => True)
    (by intro _ _ _ _ _; trivial) (fun _ _ => .inl trivial) (fun _ _ _ => trivial)
  exact ⟨q, pq, linear⟩

end World
end Observer
