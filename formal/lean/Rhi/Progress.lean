import Rhi.FenceScan

/-!
# 完了が進む間に照会してもよいか

一回の判定の間に、信号が届き、フェンスの成功が分かり、回収済みの
エントリーが消えることもある。各読み出しに対して、開始時と終了時の
完了値の間にあることだけを要求する。全ての値を同時に読めるとは仮定しない。
-/

namespace Rhi.Retirement.Entry

/-- a から b に進む間に、未成功の値が新たに増えない。
    回収済みのエントリーを取り除いてもよい。 -/
def Advances (a b : List Entry) :=
  ∀ e ∈ b, ¬e.ready → ∃ d ∈ a, d.value = e.value ∧ ¬d.ready

theorem retired_mono {a b : List Entry} {c d : Nat} (sa : Sorted a) (sb : Sorted b)
    (counter : c ≤ d) (progress : Advances a b) : retired c a ≤ retired d b := by
  by_cases z : retired c a = 0
  · rw [z]
    exact Nat.zero_le _
  have pos := Nat.pos_of_ne_zero z
  obtain ⟨le, clear⟩ := (retired_iff sa pos).mp (Nat.le_refl _)
  refine (retired_iff sb pos).mpr ⟨Nat.le_trans le counter, ?_⟩
  intro e he bound
  apply Classical.byContradiction
  intro blocked
  obtain ⟨old, mem, eq, no⟩ := progress e he blocked
  exact no (clear old mem (eq.symm ▸ bound))

end Rhi.Retirement.Entry

namespace Rhi.Retirement

/-- 先にカウンターを、後からフェンスを読んでも、各々が両端の範囲内ならよい。
    途中の値そのものがどこか一時点の完了値であったとは限らない。 -/
theorem Models.between {P : Type} {m : Retirement P} {q : Queue} {a b : State P}
    {c d v : Nat} {first last es : List Entry} (ht : m.trace.Generated)
    (start : m.Models a q c first) (finish : m.Models b q d last)
    (sorted : Entry.Sorted es) (counter : c ≤ v ∧ v ≤ d)
    (fences : Entry.Advances first es ∧ Entry.Advances es last) :
    m.reading a q ≤ Entry.retired v es ∧ Entry.retired v es ≤ m.reading b q := by
  rw [start.reading_eq ht, finish.reading_eq ht]
  exact ⟨Entry.retired_mono start.sorted sorted counter.1 fences.1,
    Entry.retired_mono sorted finish.sorted counter.2 fences.2⟩

end Rhi.Retirement

namespace Rhi.Poll

/-- 同じキューを二度読んでも、同じ答えを仮定しない。実際に読んだ順と判定を記録する。 -/
inductive Run (lo hi : Queue → Nat) : Poll → List Queue → Bool → Prop where
  | answer (b : Bool) : Run lo hi (.answer b) [] b
  | read {q : Queue} {next : Nat → Poll} {qs : List Queue} {b : Bool} (v : Nat)
      (bounds : lo q ≤ v ∧ v ≤ hi q) (rest : Run lo hi (next v) qs b) :
      Run lo hi (.read q next) (q :: qs) b

theorem stationary (c : Queue → Nat) (tree : Poll) :
    Run c c tree (tree.path c) (tree.result c) := by
  induction tree with
  | answer b => exact .answer b
  | read q next ih => exact .read (c q) ⟨Nat.le_refl _, Nat.le_refl _⟩ (ih _)

theorem test_between {lo hi : Queue → Nat} {plan : List (Queue × Nat)}
    {qs : List Queue} {b : Bool} (run : Run lo hi (test plan) qs b) :
    ((test plan).result lo → b) ∧ (b → (test plan).result hi) ∧
    qs.Sublist (plan.map Prod.fst) := by
  induction plan generalizing qs b with
  | nil =>
    rw [test] at run
    cases run
    simp [test, result]
  | cons step rest ih =>
    obtain ⟨q,n⟩ := step
    rw [test] at run
    cases run with
    | read v bounds tail =>
      by_cases pass : n ≤ v
      · simp only [ite_eq_left pass] at tail
        obtain ⟨yes, done, path⟩ := ih tail
        refine ⟨?_, ?_, path.cons_cons q⟩
        · by_cases early : n ≤ lo q
          · simpa [test, result, early] using yes
          · simp [test, result, early]
        · simpa [test, result, Nat.le_trans pass bounds.2] using done
      · simp only [ite_eq_right pass] at tail
        cases tail
        have early : ¬n ≤ lo q := fun h => pass (Nat.le_trans h bounds.1)
        simp [test, result, early]

end Rhi.Poll

namespace Rhi.Retirement

variable {P : Type} (m : Retirement P)

/-- 成功なら終了時に全点が完了。失敗なら開始時に未完了の点があった。
    ここでは全キューの完了値が単調に進む場合を扱う。 -/
def During (xs : List P) (tree : Poll) :=
  ∀ a b, m.Possible a → m.Possible b → (∀ q, m.reading a q ≤ m.reading b q) →
    ∀ qs answer, Poll.Run (m.reading a) (m.reading b) tree qs answer →
      (m.All a xs → answer) ∧ (answer → m.All b xs)

theorem during_correct (ht : m.trace.Generated) (xs : List P) :
    m.During xs (m.compile xs) := by
  intro a b okA okB _ qs answer run
  obtain ⟨yes, done, _⟩ := Poll.test_between run
  exact ⟨fun h => yes ((m.correct ht xs a okA).mpr h),
    fun h => (m.correct ht xs b okB).mp (done h)⟩

theorem During.correct {m : Retirement P} {xs : List P} {tree : Poll}
    (ok : m.During xs tree) : m.Correct xs tree := by
  intro s valid
  have fixed := ok s s valid valid (fun _ => Nat.le_refl _) _ _ (Poll.stationary _ tree)
  exact ⟨fixed.2, fixed.1⟩

/-- 進行中の照会も同じ回数で判定できる。下限の反例には途中で進まない場合を使う。 -/
theorem during_optimal (ht : m.trace.Generated) (xs : List P) :
    m.During xs (m.compile xs) ∧
    (∀ lo hi qs answer, Poll.Run lo hi (m.compile xs) qs answer →
      qs.length ≤ (m.queues xs).length) ∧
    ∀ tree, m.During xs tree →
      (m.queues xs).length ≤ (tree.path (m.reading (m.least xs))).length := by
  refine ⟨m.during_correct ht xs, ?_, fun t ok => (m.optimal ht xs).2.2 t ok.correct⟩
  intro lo hi qs answer run
  simpa [checklist] using (Poll.test_between run).2.2.length_le

end Rhi.Retirement
