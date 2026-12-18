import Rhi.HostQueues

/-!
# 正確な回収判定を与える閾値の全体

キューごとに一つの閾値を選び、完了値が全てそれ以上なら成功とする。
閾値 0 は照会を省くことを表す。正確な判定を与える閾値の組は、
各成分を独立に下限から上限まで選ぶことで全て尽くせる。
-/

namespace Rhi.Retirement

variable {P : Type} (m : Retirement P)

/-- キュー q で確認すべき最終値。該当する点がなければ 0。 -/
def threshold (xs : List P) (q : Queue) : Nat :=
  (0 :: (xs.filter (fun x => m.trace.queue x == q)).map m.trace.value).max (by simp)

theorem threshold_le {xs : List P} {q : Queue} {n : Nat} :
    m.threshold xs q ≤ n ↔ ∀ x ∈ xs, m.trace.queue x = q → m.trace.value x ≤ n := by
  rw [threshold, List.max_le_iff]
  constructor
  · intro bound x hx eq
    exact bound _ (List.mem_cons.mpr (.inr (List.mem_map.mpr
      ⟨x, List.mem_filter.mpr ⟨hx, beq_iff_eq.mpr eq⟩, rfl⟩)))
  · intro all v hv
    rcases List.mem_cons.mp hv with eq | mem
    · exact eq.symm ▸ Nat.zero_le n
    · obtain ⟨x, hx, rfl⟩ := List.mem_map.mp mem
      obtain ⟨here, eq⟩ := List.mem_filter.mp hx
      exact all x here (eq_of_beq eq)

open Classical in
/-- 照会の返り値。キュー内の完了済み発行点の最大値。該当する点がなければ 0。 -/
noncomputable def reading (s : State P) (q : Queue) : Nat :=
  m.threshold (m.trace.points.filter fun x => decide (m.Complete s x)) q

theorem reading_le {s : State P} {q : Queue} {n : Nat} :
    m.reading s q ≤ n ↔ ∀ x, m.Complete s x → m.trace.queue x = q → m.trace.value x ≤ n := by
  classical
  simp only [reading, m.threshold_le, List.mem_filter, m.trace.issued, true_and, decide_eq_true_eq]

/-- 完了値が正の v に達していれば、ちょうどその値の完了点がある。 -/
theorem at_value (ht : m.trace.Generated) {s : State P} (ok : m.Possible s)
    {q : Queue} {v : Nat} (pos : 0 < v) (le : v ≤ m.reading s q) :
    ∃ x, m.Complete s x ∧ m.trace.queue x = q ∧ m.trace.value x = v := by
  classical
  let points := m.trace.points.filter fun x => decide (m.Complete s x)
  let values := (points.filter fun y => m.trace.queue y == q).map m.trace.value
  have existsMax : m.reading s q ∈ 0 :: values := List.max_mem (by simp)
  rcases List.mem_cons.mp existsMax with zero | mem
  · omega
  obtain ⟨y, hy, eq⟩ := List.mem_map.mp mem
  obtain ⟨here, queue⟩ := List.mem_filter.mp hy
  have bound : v ≤ m.trace.value y := eq.symm ▸ le
  obtain ⟨x, same, val⟩ := ht.dense pos bound
  exact ⟨x, m.fifo ok same (val.symm ▸ bound) (of_decide_eq_true (List.mem_filter.mp here).2),
    same.trans (eq_of_beq queue), val⟩

theorem at_least (ht : m.trace.Generated) {s : State P} (ok : m.Possible s) (x : P) :
    m.trace.value x ≤ m.reading s (m.trace.queue x) ↔ m.Complete s x := by
  constructor
  · intro le
    obtain ⟨y, done, same, val⟩ := m.at_value ht ok (ht.positive x) le
    exact m.fifo ok same.symm (Nat.le_of_eq val.symm) done
  · exact fun done => m.reading_le.mp (Nat.le_refl _) x done rfl

/-- これより小さい値では、必要な信号か回収条件の欠落を見逃す。 -/
def lower (xs : List P) := m.threshold (m.basis xs)

/-- これより大きい値では、無関係な後続作業の完了まで要求する。 -/
def upper (xs : List P) := m.threshold (m.trace.points.filter (m.proves xs))

theorem upper_eq (xs : List P) (q : Queue) :
    m.upper xs q = m.reading (m.least xs) q := by
  classical
  simp only [upper, reading]
  congr 2
  funext x
  exact Bool.eq_iff_iff.mpr (by simp [m.proves_iff])

def Exact (xs : List P) (limit : Queue → Nat) :=
  ∀ s, m.Possible s → ((∀ q, limit q ≤ m.reading s q) ↔ m.All s xs)

theorem lower_exact (ht : m.trace.Generated) (xs : List P) : m.Exact xs (m.lower xs) := by
  intro s ok
  rw [m.sufficient ht ok]
  constructor
  · intro h x hx
    exact (m.at_least ht ok x).mp (m.threshold_le.mp (h _) x hx rfl)
  · intro h q
    apply m.threshold_le.mpr
    intro x hx eq
    subst q
    exact (m.at_least ht ok x).mpr (h x hx)

theorem bounds (ht : m.trace.Generated) (xs : List P) (q : Queue) :
    m.lower xs q ≤ m.upper xs q := by
  rw [m.upper_eq]
  exact (m.lower_exact ht xs _ (m.least_possible ht xs)).mpr (m.least_all xs) q

/-- 同じキューの必要な点の直前までは、失敗する状態でも確認できる。
    そのため、別のキューの閾値を上げても下限を引き下げることはできない。 -/
theorem exact_iff (ht : m.trace.Generated) (xs : List P) (limit : Queue → Nat) :
    m.Exact xs limit ↔ ∀ q, m.lower xs q ≤ limit q ∧ limit q ≤ m.upper xs q := by
  constructor
  · intro correct q
    have ok := m.least_possible ht xs
    have success := (correct _ ok).mpr (m.least_all xs)
    refine ⟨m.threshold_le.mpr ?_, by rw [m.upper_eq]; exact success q⟩
    intro x hx xq
    apply Nat.le_of_not_lt
    intro low
    obtain ⟨bad, valid, missing, same⟩ := m.indispensable ht hx
    apply missing
    apply (correct bad valid).mp
    intro r
    by_cases zero : limit r = 0
    · omega
    obtain ⟨y, done, yr, val⟩ := m.at_value ht ok (Nat.pos_of_ne_zero zero) (success r)
    have kept := (same y (by
      intro eq
      rw [val, ← yr, eq, xq]
      exact low)).mp done
    exact val ▸ m.reading_le.mp (Nat.le_refl _) y kept yr
  · intro limits s ok
    constructor
    · intro success
      exact (m.lower_exact ht xs s ok).mp (fun q => Nat.le_trans (limits q).1 (success q))
    · intro all q
      apply Nat.le_trans (limits q).2
      apply m.threshold_le.mpr
      intro x hx eq
      have done := (m.inference ht xs x).mp (List.mem_filter.mp hx).2 s ok all
      exact m.reading_le.mp (Nat.le_refl _) x done eq

end Rhi.Retirement
