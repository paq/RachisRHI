import Observer.Post

/-!
# 日記を読み返す

一晩の記録に、さらに何晩分の記憶を加えてもよい。I は記録を区別する添字。
法則だけが毎晩同じであり、開錠方法も配達の遅れも同じとは仮定しない。
-/

namespace Observer.Post

structure Page (E : Type) where
  key : E → Nat
  arrival : E → Nat

variable {E I : Type} {p q : World E} {pages : I → Page E}

def Compatible (p : World E) (pages : I → Page E) : Prop :=
  ∀ i, Possible p (pages i).key (pages i).arrival

/-- 観測者が何をいつ開けたかも、そっくり同じまま弱い法則で再現できる。 -/
theorem replay (fin : Small E) (pq : Inside p q) (h : Compatible q pages) :
    Compatible p pages :=
  fun i => (possible_iff fin p _ _).mpr (fun _ _ xy => necessary (h i) (pq xy))

theorem free_replay (fin : Small E) (h : Compatible p pages) :
    Compatible (free E) pages := by
  apply replay fin _ h
  intro x y eq
  exact (show x = y from eq) ▸ p.refl x

/-- 二つの異なる窓の順序について、肯定まで確定する日記はない。 -/
theorem certain_iff (fin : Small E) (h : Compatible p pages) (x y : E) :
    (∀ q : World E, Compatible q pages → q x y) ↔ x = y :=
  ⟨fun must => must _ (free_replay fin h), fun eq q _ => eq ▸ q.refl x⟩

/-- 否定は正確に分かる。x の開錠前に y の知らせが一度も届かなかったなら、
    x を y の必要条件に加えた別の街を作れる。 -/
theorem not_ruled_out (fin : Small E) (h : Compatible p pages) (x y : E) :
    (∃ q : World E, Compatible q pages ∧ q x y) ↔
      ∀ i, (pages i).key x ≤ (pages i).arrival y := by
  constructor
  · rintro ⟨q, ok, xy⟩ i
    exact necessary (ok i) xy
  · intro allowed
    by_cases eq : x = y
    · exact ⟨p, h, eq ▸ p.refl x⟩
    have ne : ¬free E y x := fun e => eq (Eq.symm e)
    refine ⟨(free E).link x y ne, ?_, .inr ⟨rfl, rfl⟩⟩
    intro i
    apply (possible_iff fin _ _ _).mpr
    intro a b rel
    change a = b ∨ a = x ∧ y = b at rel
    rcases rel with rfl | ⟨rfl, rfl⟩
    · exact necessary (h i) (p.refl a)
    · exact allowed i

/-- 開錠手順や発言が日記だけで決まるなら、手順を変えても反例は残る。
    policy が過去の記憶に合わせて次の行動を選ぶ場合も、同じ日記は同じ手順を満たす。 -/
theorem no_positive_verdict (fin : Small E) {x y : E} (ne : x ≠ y)
    (policy saysYes : (I → Page E) → Prop)
    (sound : ∀ (w : World E) log, policy log → Compatible w log → saysYes log → w x y)
    (used : policy pages) (ok : Compatible p pages) : ¬saysYes pages :=
  fun yes => ne (sound (free E) pages used (free_replay fin ok) yes)

/-- 全窓の鍵が同時に開く場合、どんな法則でも可能な手紙の記録は同じ。 -/
theorem passive (fin : Small E) (p : World E) (n : Nat) (d : E → Nat) :
    Possible p (fun _ => n) d ↔ ∀ x, n ≤ d x := by
  rw [possible_iff fin]
  exact ⟨fun fits x => fits (p.refl x), fun h _ y _ => h y⟩

open Classical

/-- 一つの窓だけを指定した回まで閉じておく。 -/
noncomputable def hold (x : E) (delay : Nat) (z : E) := if z = x then delay else 0

theorem hold_earliest (fin : Small E) (p : World E) (x y : E) (delay : Nat) :
    earliest fin p (hold x delay) y = if p x y then delay else 0 := by
  by_cases xy : p x y
  · rw [ite_eq_left xy]
    apply Nat.le_antisymm
    · rw [earliest_le]
      intro z _
      unfold hold
      split <;> omega
    · simpa [hold] using earliest_ge fin p (hold x delay) xy
  · rw [ite_eq_right xy]
    apply Nat.eq_zero_of_le_zero
    rw [earliest_le]
    intro z zy
    have ne : z ≠ x := fun e => xy (e ▸ zy)
    simp [hold, ne]

/-- 注意。「届き得る」という存在命題。一晩待って届かなかったこととは違う。 -/
theorem can_arrive_before_unlock (fin : Small E) (p : World E) (x y : E) :
    (∃ d, Possible p (hold x 1) d ∧ d y = 0) ↔ ¬p x y := by
  constructor
  · rintro ⟨d, ok, early⟩ xy
    have h := necessary ok xy
    simp [hold, early] at h
  · intro xy
    exact ⟨_, earliest_possible fin p (hold x 1), by rw [hold_earliest, ite_eq_right xy]⟩

end Observer.Post
