import Observer.Changes

/-!
# たった一ビットの問い

n 軒の全ての依存を当てる難しさと、依存の総数が奇数かを当てる難しさを比べる。
数えるのは異なる二軒の間の必要関係で、推移律から従うものも含める。
-/

namespace Observer.Post

open Classical
variable {E A : Type} {m n k : Nat}

def pairs : Nat → Nat
  | 0 => 0
  | n+1 => pairs n + n

theorem pairs_formula (n : Nat) : pairs n = n * (n-1) / 2 := by
  have h : 2 * pairs n = n * n - n := by
    induction n with
    | zero => rfl
    | succ n ih =>
      have sq : n ≤ n * n := by
        cases n with
        | zero => omega
        | succ n => rw [Nat.succ_mul]; omega
      rw [pairs, Nat.mul_add, ih, Nat.succ_mul n (n+1), Nat.mul_succ n n]
      omega
  rw [Nat.mul_sub, Nat.mul_one]
  omega

private def unordered : List E → List (E × E)
  | [] => []
  | x :: xs => xs.map (x, ·) ++ unordered xs

private theorem unordered_length (xs : List E) : (unordered xs).length = pairs xs.length := by
  induction xs with
  | nil => rfl
  | cons x xs ih => simp [unordered, pairs, ih, Nat.add_comm]

private theorem covers {x y : E} {xs : List E} (hx : x ∈ xs) (hy : y ∈ xs) (ne : x ≠ y) :
    (x,y) ∈ unordered xs ∨ (y,x) ∈ unordered xs := by
  induction xs with
  | nil => simp at hx
  | cons z xs ih =>
    rw [unordered]
    rcases List.mem_cons.mp hx with rfl | mx <;> rcases List.mem_cons.mp hy with rfl | my
    · exact (ne rfl).elim
    · exact .inl (List.mem_append_left _ (List.mem_map_of_mem my))
    · exact .inr (List.mem_append_left _ (List.mem_map_of_mem mx))
    · exact (ih mx my).imp (List.mem_append_right _) (List.mem_append_right _)

private noncomputable def comparable (p : World E) (z : E × E) :=
  decide (p z.1 z.2 ∨ p z.2 z.1)

/-- 一方向でも順序がつく組の総数。 -/
noncomputable def weight (p : World (Fin n)) : Nat :=
  (unordered (List.finRange n)).countP (comparable p)

theorem weight_le (p : World (Fin n)) : weight p ≤ pairs n := by
  unfold weight
  simpa only [unordered_length, List.length_finRange] using
    (List.countP_le_length (l := unordered (List.finRange n)) (p := comparable p))

private theorem count_drop {f g : E → Bool} {x : E} {xs : List E}
    (mono : ∀ y, f y → g y) (mem : x ∈ xs) (lost : ¬f x) (had : g x) :
    xs.countP f < xs.countP g := by
  induction xs with
  | nil => simp at mem
  | cons y ys ih =>
    rw [List.countP_cons, List.countP_cons]
    rcases List.mem_cons.mp mem with rfl | h
    · have := List.countP_mono_left (l := ys) (fun y _ => mono y)
      simp only [ite_eq_right lost, ite_eq_left had]
      omega
    · have := ih h
      have := mono y
      split <;> split <;> first | omega | contradiction | solve_by_elim

theorem weight_drop {p q : World (Fin n)} (sub : Inside q p) (ne : p ≠ q) :
    weight q < weight p := by
  have miss : ∃ x y, p x y ∧ ¬q x y := by
    apply Classical.byContradiction
    intro h
    apply ne
    exact World.ext (funext fun x => funext fun y => propext
      ⟨fun xy => Classical.byContradiction fun no => h ⟨x, y, xy, no⟩, fun xy => sub xy⟩)
  obtain ⟨x,y,xy,no⟩ := miss
  have diff : x ≠ y := fun e => no (e ▸ q.refl x)
  have back : ¬q y x := fun yx => diff (p.anti xy (sub yx))
  have mono (z : Fin n × Fin n) : comparable q z → comparable p z := by
    simp only [comparable, decide_eq_true_eq]
    exact fun h => h.imp (fun l => sub l) (fun r => sub r)
  rcases covers (List.mem_finRange x) (List.mem_finRange y) diff with l | r
  · exact count_drop mono l (by simp [comparable, no, back]) (by simp [comparable, xy])
  · exact count_drop mono r (by simp [comparable, no, back]) (by simp [comparable, xy])

theorem descent_bound {H : Hypotheses (Fin n)} {f : World (Fin n) → A}
    {p : World (Fin n)} (chain : Descent H f k p) : k + weight p ≤ pairs n := by
  induction chain with
  | first => simpa using weight_le _
  | @remove _ p q _ _ sub diff ih =>
    have := weight_drop sub (fun e => diff (congrArg _ e))
    omega

/-!
全順序 0 < 1 < ... から、一回に一本ずつ矢印を外す。
行き先 j の小さい順、同じ j では出発点 i の大きい順。
残った i → j と j → k に対して、i → k の番号は j → k より大きい。
したがって一手ごとに推移律が保たれる。
-/

private def number (i j : Nat) := pairs j + (j - 1 - i)

private theorem has_number (i : Nat) (lt : i < pairs n) :
    ∃ x y : Fin n, x < y ∧ number x.val y.val = i := by
  induction n with
  | zero => simp [pairs] at lt
  | succ n ih =>
    rw [pairs] at lt
    by_cases h : i < pairs n
    · obtain ⟨x,y,xy,eq⟩ := ih h
      exact ⟨x.castSucc, y.castSucc, xy, eq⟩
    · refine ⟨⟨n - 1 - (i - pairs n), by omega⟩, ⟨n, by omega⟩, ?_, ?_⟩
      · change n - 1 - (i - pairs n) < n
        omega
      · simp only [number]
        omega

def remaining (n k : Nat) : World (Fin n) where
  rel x y := x = y ∨ x < y ∧ k ≤ number x.val y.val
  refl _ := .inl rfl
  trans := by
    rintro x y z (rfl | ⟨xy, _⟩) yz
    · exact yz
    rcases yz with rfl | ⟨yz, late⟩
    · exact .inr ⟨xy, by assumption⟩
    · simp only [number] at late ⊢
      exact .inr ⟨by omega, by omega⟩
  anti := by
    intro x y xy yx
    rcases xy with rfl | ⟨lt, _⟩
    · rfl
    rcases yx with rfl | ⟨gt, _⟩ <;> omega

theorem full_descent (le : k ≤ pairs n) :
    Descent (fun _ => True) id k (remaining n k) := by
  induction k with
  | zero => exact .first trivial
  | succ k ih =>
    refine .remove (ih (by omega)) trivial ?_ ?_
    · rintro x y (eq | ⟨xy,late⟩)
      · exact .inl eq
      · exact .inr ⟨xy, by omega⟩
    · intro eq
      obtain ⟨x, y, xy, rank⟩ := has_number k le
      have h : remaining n k x y := .inr ⟨xy, Nat.le_of_eq rank.symm⟩
      change remaining n k = remaining n (k+1) at eq
      rw [eq] at h
      rcases h with e | ⟨_, late⟩ <;> omega

noncomputable def oddCount (p : World (Fin n)) : Bool := decide (weight p % 2 = 1)

/-- 最長の列では一回の変化で一本しか消えないので、偶奇も毎回変わる。 -/
theorem parity_descent {p : World (Fin n)} (chain : Descent (fun _ => True) id k p)
    (full : k + weight p = pairs n) : Descent (fun _ => True) oddCount k p := by
  induction chain with
  | first => exact .first trivial
  | @remove k p q old _ sub diff ih =>
    have bound := descent_bound old
    have drop := weight_drop sub diff
    refine .remove (ih (by omega)) trivial sub ?_
    simp [oddCount]
    omega

private theorem optimum {fin : Small (Fin n)} {f : World (Fin n) → A} {p : World (Fin n)}
    (long : Descent (fun _ => True) f (pairs n) p) :
    (∃ r, Converges fin (fun _ => True) f r ∧ AtMost fin (fun _ => True) r k) ↔
      pairs n ≤ k := by
  rw [exact_changes]
  exact ⟨fun h => h _ _ long, fun h _ _ chain => by have := descent_bound chain; omega⟩

/-- 全関係を言い当てるにも、たった一ビットの偶奇を言い当てるにも、
    最悪の場合に必要な訂正回数はちょうど n(n-1)/2 回。初回の発表は数えない。 -/
theorem one_bit (n k : Nat) (fin : Small (Fin n)) :
    ((∃ r, Converges fin (fun _ => True) id r ∧ AtMost fin (fun _ => True) r k) ↔
      n * (n-1) / 2 ≤ k) ∧
    ((∃ r, Converges fin (fun _ => True) oddCount r ∧ AtMost fin (fun _ => True) r k) ↔
      n * (n-1) / 2 ≤ k) := by
  rw [← pairs_formula]
  have chain := full_descent (Nat.le_refl (pairs n))
  have := descent_bound chain
  exact ⟨optimum chain, optimum (parity_descent chain (by omega))⟩

end Observer.Post
