import Rhi.Thresholds

/-!
# 最小のキュー照会数

一つの固定された論理状態に対する判定を考える。一回の照会で一つのキューの
完了値を丸ごと読める。次の照会を決めるのに、それまでの答えを全て使ってよい。

上限は、必要なキューをそれぞれ一回だけ読む手順で示す。
下限では、全ての正しい手順に共通の一つの状態で、必要なキューを全て読ませる。
-/

namespace Rhi

/-- 完了値を一つ受け取るたびに、次の動作を自由に選べる決定木。 -/
inductive Poll where
  | answer (value : Bool)
  | read (q : Queue) (next : Nat → Poll)

namespace Poll

def result (counters : Queue → Nat) : Poll → Bool
  | .answer b => b
  | .read q next => (next (counters q)).result counters

def path (counters : Queue → Nat) : Poll → List Queue
  | .answer _ => []
  | .read q next => q :: (next (counters q)).path counters

theorem unchanged {a b : Queue → Nat} {q : Queue} (tree : Poll)
    (same : ∀ r, r ≠ q → a r = b r) (skip : q ∉ tree.path a) :
    tree.result a = tree.result b := by
  induction tree with
  | answer => rfl
  | read r next ih =>
    simp only [path, List.mem_cons, not_or] at skip
    simp only [result, ← same r (Ne.symm skip.1)]
    exact ih _ skip.2

/-- チェックリストの先頭から検査し、最初の失敗で打ち切る。 -/
def test : List (Queue × Nat) → Poll
  | [] => .answer true
  | (q, n) :: rest => .read q fun value =>
      if n ≤ value then test rest else .answer false

theorem test_iff (plan : List (Queue × Nat)) (c : Queue → Nat) :
    (test plan).result c ↔ ∀ item ∈ plan, item.2 ≤ c item.1 := by
  induction plan with
  | nil => simp [test, result]
  | cons step rest ih =>
    obtain ⟨q, n⟩ := step
    by_cases le : n ≤ c q <;> simp [test, result, le, ih]

theorem path_bound (plan : List (Queue × Nat)) (c : Queue → Nat) :
    ((test plan).path c).Sublist (plan.map Prod.fst) := by
  induction plan with
  | nil => exact .slnil
  | cons step rest ih =>
    obtain ⟨q, n⟩ := step
    simp only [test, path, List.map_cons]
    split
    · exact ih.cons_cons q
    · exact (List.nil_sublist _).cons_cons q

end Poll

namespace Retirement

variable {P : Type} (m : Retirement P)

/-- 実行用。必要なキューと、それぞれの最小の閾値を返す。 -/
def checklist (xs : List P) : List (Queue × Nat) :=
  (m.queues xs).map fun q => (q, m.lower xs q)

def compile (xs : List P) := Poll.test (m.checklist xs)

def Correct (xs : List P) (tree : Poll) :=
  ∀ s, m.Possible s → (tree.result (m.reading s) ↔ m.All s xs)

theorem compile_iff (xs : List P) (c : Queue → Nat) :
    (m.compile xs).result c ↔ ∀ q, m.lower xs q ≤ c q := by
  rw [compile, Poll.test_iff]
  constructor
  · intro pass q
    by_cases mem : q ∈ m.queues xs
    · exact pass _ (List.mem_map.mpr ⟨q, mem, rfl⟩)
    exact m.threshold_le.mpr fun x hx eq => (mem (m.queues_iff.mpr ⟨x, hx, eq⟩)).elim
  · intro all step mem
    obtain ⟨q, _, rfl⟩ := List.mem_map.mp mem
    exact all q

theorem correct (ht : m.trace.Generated) (xs : List P) : m.Correct xs (m.compile xs) :=
  fun s ok => (m.compile_iff xs _).trans (m.lower_exact ht xs s ok)

theorem path_bound (xs : List P) (c : Queue → Nat) :
    ((m.compile xs).path c).Sublist (m.queues xs) := by
  simpa [compile, checklist, Function.comp_def] using Poll.path_bound (m.checklist xs) c

theorem agrees {x : P} {s u : State P} (same : m.AgreeBelow x s u)
    (r : Queue) (ne : r ≠ m.trace.queue x) : m.reading s r = m.reading u r := by
  have away (y : P) (yr : m.trace.queue y = r) : m.Complete s y ↔ m.Complete u y :=
    same y fun yx => (ne (yr.symm.trans yx)).elim
  apply Nat.le_antisymm
  · exact m.reading_le.mpr fun y done yr =>
      m.reading_le.mp (Nat.le_refl _) y ((away y yr).mp done) yr
  · exact m.reading_le.mpr fun y done yr =>
      m.reading_le.mp (Nat.le_refl _) y ((away y yr).mpr done) yr

/-- どんな正しい照会手順でも、least xs では選ばれた全てのキューを読む。 -/
theorem must_read (ht : m.trace.Generated) {xs : List P} {tree : Poll}
    (ok : m.Correct xs tree) : m.queues xs ⊆ tree.path (m.reading (m.least xs)) := by
  intro q required
  apply Classical.byContradiction
  intro skip
  obtain ⟨x, hx, rfl⟩ := m.queues_iff.mp required
  obtain ⟨bad, valid, missing, same⟩ := m.indispensable ht hx
  have yes := (ok _ (m.least_possible ht xs)).mpr (m.least_all xs)
  have equal := tree.unchanged (m.agrees same) skip
  exact missing ((ok bad valid).mp (equal ▸ yes))

/-- 必要十分な最悪時照会回数。判定には早過ぎても遅過ぎてもいけない。 -/
theorem optimal (ht : m.trace.Generated) (xs : List P) :
    m.Correct xs (m.compile xs) ∧
    (∀ c, ((m.compile xs).path c).length ≤ (m.queues xs).length) ∧
    ∀ tree, m.Correct xs tree →
      (m.queues xs).length ≤ (tree.path (m.reading (m.least xs))).length :=
  ⟨m.correct ht xs, fun c => (m.path_bound xs c).length_le,
    fun _ ok => (m.distinct xs).length_le_of_subset (m.must_read ht ok)⟩

end Retirement
end Rhi
