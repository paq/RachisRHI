import Rhi.Poll

/-!
# Vulkan の二つの確認経路

一つの安定した読み取りで、エラーが起きない場合を扱う。
pending は値の非減少順。同じ値が複数回並んでもよい。
回収用フェンスがないエントリーは ready = true としておく。
-/

namespace Rhi.Retirement

structure Entry where
  value : Nat
  ready : Bool
  deriving Repr, DecidableEq

namespace Entry

/-- VulkanQueueManager の retiredValue に対応する走査。 -/
def retired (counter : Nat) : List Entry → Nat
  | [] => counter
  | e :: es =>
    if counter < e.value then counter
    else if e.ready then retired counter es else e.value - 1

/-- waitRetirementFencesFor の時間ゼロの場合。呼び出し側が信号を先に検査する。 -/
def passes (target : Nat) : List Entry → Bool
  | [] => true
  | e :: es =>
    if target < e.value then true else e.ready && passes target es

def Sorted (es : List Entry) := es.Pairwise fun a b => a.value ≤ b.value

def Clear (es : List Entry) (target : Nat) :=
  ∀ e ∈ es, e.value ≤ target → e.ready

variable {es : List Entry} {counter target : Nat} {e : Entry}

private theorem above (sorted : Sorted (e :: es)) (later : target < e.value) :
    Clear (e :: es) target := by
  have tail := (List.pairwise_cons.mp sorted).1
  intro x hx le
  rcases List.mem_cons.mp hx with rfl | mem
  · omega
  · have step : e.value ≤ x.value := tail x mem
    omega

private theorem next (le : e.value ≤ target) :
    Clear (e :: es) target ↔ e.ready ∧ Clear es target :=
  ⟨fun ok => ⟨ok e List.mem_cons_self le, fun _ h => ok _ (List.mem_cons_of_mem _ h)⟩,
   fun ⟨ready, tail⟩ x hx lt => (List.mem_cons.mp hx).elim
      (fun eq => eq.symm ▸ ready) (fun mem => tail x mem lt)⟩

theorem passes_iff (sorted : Sorted es) : passes target es ↔ Clear es target := by
  induction es with
  | nil => simp [passes, Clear]
  | cons e es ih =>
    rw [passes]
    split
    · rename_i later
      exact ⟨fun _ => above sorted later, fun _ => rfl⟩
    · rename_i h
      rw [Bool.and_eq_true_iff, ih (List.pairwise_cons.mp sorted).2, next (Nat.le_of_not_lt h)]

theorem retired_le (counter : Nat) (es : List Entry) : retired counter es ≤ counter := by
  induction es with
  | nil => exact Nat.le_refl _
  | cons e es ih =>
    rw [retired]
    split
    · exact Nat.le_refl _
    · split <;> omega

theorem retired_iff (sorted : Sorted es) (positive : 0 < target) :
    target ≤ retired counter es ↔ target ≤ counter ∧ Clear es target := by
  induction es with
  | nil => simp [retired, Clear]
  | cons e es ih =>
    have tail : Sorted es := (List.pairwise_cons.mp sorted).2
    by_cases high : target < e.value
    · have good := above sorted high
      rw [retired, and_iff_left good]
      split
      · exact Iff.rfl
      · split
        · rw [ih tail]
          exact and_iff_left (fun _ h => good _ (List.mem_cons_of_mem _ h))
        · omega
    · rw [retired, next (Nat.le_of_not_lt high)]
      split
      · omega
      · split
        · rename_i ready
          simp [ready, ih tail]
        · rename_i blocked
          simp [blocked]
          omega

/-- 抑えられた完了値と個別の照会は、同じ瞬間なら全ての正の閾値で一致する。 -/
theorem agree (sorted : Sorted es) (positive : 0 < target) :
    target ≤ retired counter es ↔ target ≤ counter ∧ passes target es := by
  rw [passes_iff sorted, retired_iff sorted positive]

/-!
## バッチの先頭にフェンスを置く理由

collectQueue は前から一件ずつ取り出す。バッチが同じタイムライン値を共有するとき、
成功済みのエントリーの後ろに同じ値で未成功のものが隠れていてはいけない。
フェンスを先頭だけに置けば、この条件を満たす。
-/

def collected (counter : Nat) (es : List Entry) : List Entry :=
  es.takeWhile (fun e => decide (e.value ≤ counter) && e.ready)

def HeadFirst (es : List Entry) :=
  es.Pairwise fun a b => a.value = b.value → a.ready → b.ready

/-- 取り出される列は、報告した完了値までのエントリーの全てで、それ以外を含まない。 -/
theorem collected_eq (sorted : Sorted es) (head : HeadFirst es)
    (positive : ∀ x ∈ es, 0 < x.value) (counter : Nat) :
    collected counter es = es.filter (fun x => decide (x.value ≤ retired counter es)) := by
  induction es with
  | nil => rfl
  | cons e es ih =>
    obtain ⟨first, rest⟩ := List.pairwise_cons.mp sorted
    obtain ⟨group, groups⟩ := List.pairwise_cons.mp head
    rw [collected, List.takeWhile_cons]
    simp only [Bool.and_eq_true_iff, decide_eq_true_eq]
    split
    · rename_i pass
      have ok : e.value ≤ retired counter es := by
        refine (retired_iff rest (positive e List.mem_cons_self)).mpr ⟨pass.1, ?_⟩
        intro x hx le
        exact group x hx (Nat.le_antisymm (first x hx) le) pass.2
      have same : retired counter (e :: es) = retired counter es := by
        simp [retired, Nat.not_lt_of_le pass.1, pass.2]
      rw [same, List.filter_cons_of_pos (by simpa using ok)]
      exact congrArg (List.cons e) (ih rest groups (fun x hx =>
        positive x (List.mem_cons_of_mem _ hx)))
    · rename_i stop
      apply Eq.symm
      apply List.filter_eq_nil_iff.mpr
      intro x hx done
      have le : e.value ≤ x.value :=
        (List.mem_cons.mp hx).elim (fun eq => Nat.le_of_eq (congrArg value eq.symm)) (first x)
      have past := Nat.le_trans le (of_decide_eq_true done)
      have clear := (retired_iff sorted (positive e List.mem_cons_self)).mp past
      exact stop ⟨clear.1, clear.2 e List.mem_cons_self (Nat.le_refl _)⟩

/-- フェンスを二件目に移すと、報告値は 0 のままでも一件目の参照だけ解放される。 -/
theorem late_fence :
    let entries : List Entry := [⟨1,true⟩, ⟨1,false⟩]
    retired 1 entries = 0 ∧ collected 1 entries = [⟨1,true⟩] := by decide

end Entry
variable {P : Type} (m : Retirement P)

/-- エントリーが回収済みか未回収かを問わず、完了報告を妨げる値の集合を合わせる。
    同じ提出の二つ目以降のエントリーに、同じフェンスを複製する必要はない。 -/
structure Models (s : State P) (q : Queue) (counter : Nat) (es : List Entry) : Prop where
  sorted : Entry.Sorted es
  issued : counter = 0 ∨ ∃ x, m.trace.queue x = q ∧ counter ≤ m.trace.value x
  signal : ∀ x, m.trace.queue x = q → (s.signal x ↔ m.trace.value x ≤ counter)
  blocked : ∀ v,
    (∃ e ∈ es, e.value = v ∧ ¬e.ready) ↔
    (∃ g, m.trace.queue g = q ∧ m.trace.value g = v ∧ m.fenced g ∧ ¬s.cleared g)

variable {m : Retirement P} {s : State P} {q : Queue} {counter : Nat} {es : List Entry}

theorem Models.clear (matchUp : m.Models s q counter es) {x : P} (hx : m.trace.queue x = q) :
    Entry.Clear es (m.trace.value x) ↔ ∀ g, m.guard g x → s.cleared g := by
  constructor
  · intro ready g hg
    obtain ⟨f, gx, le⟩ := m.guard_iff.mp hg
    apply Classical.byContradiction
    intro wait
    obtain ⟨item, mem, eq, no⟩ :=
      (matchUp.blocked _).mpr ⟨g, gx.trans hx, rfl, f, wait⟩
    exact no (ready item mem (eq.symm ▸ le))
  · intro clear item mem le
    apply Classical.byContradiction
    intro no
    obtain ⟨g, gq, eq, f, wait⟩ := (matchUp.blocked _).mp ⟨item, mem, rfl, no⟩
    exact wait (clear g (m.guard_iff.mpr ⟨f, gq.trans hx.symm, eq.symm ▸ le⟩))

theorem Models.status (matchUp : m.Models s q counter es) {x : P} (hx : m.trace.queue x = q) :
    m.trace.value x ≤ counter ∧ Entry.passes (m.trace.value x) es ↔ m.Complete s x := by
  rw [Entry.passes_iff matchUp.sorted, matchUp.clear hx, ← matchUp.signal x hx, Complete]

theorem Models.value (matchUp : m.Models s q counter es) (ht : m.trace.Generated)
    {x : P} (hx : m.trace.queue x = q) :
    m.trace.value x ≤ Entry.retired counter es ↔ m.Complete s x :=
  (Entry.agree matchUp.sorted (ht.positive x)).trans (matchUp.status hx)

/-- 計算された数値そのものが決定木の読み出す値になる。
    先頭のオフセットや欠番がある場合には、上の閾値ごとの定理と区別する。 -/
theorem Models.reading_eq (matchUp : m.Models s q counter es) (ht : m.trace.Generated) :
    m.reading s q = Entry.retired counter es := by
  apply Nat.le_antisymm
  · exact m.reading_le.mpr fun _ done hx => (matchUp.value ht hx).mpr done
  · have le := Entry.retired_le counter es
    by_cases zero : Entry.retired counter es = 0
    · rw [zero]
      exact Nat.zero_le _
    rcases matchUp.issued with eq | ⟨x, hx, bound⟩
    · omega
    obtain ⟨y, same, value⟩ := ht.dense (Nat.pos_of_ne_zero zero) (Nat.le_trans le bound)
    have yq := same.trans hx
    have done := (matchUp.value ht yq).mp (Nat.le_of_eq value)
    exact value ▸ m.reading_le.mp (Nat.le_refl _) y done yq

end Rhi.Retirement
