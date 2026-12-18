import Observer.Pairs

/-!
# 自ら実験を選ぶ局員

一晩の中のフィードバックは Rule、何晩にもわたるフィードバックは Strategy で表す。
値が未知の上限 B は、全ての手紙に共通でなければならない。

実験をどれだけ工夫しても、真の依存をいくつか消した街は、任意の有限の日記を
真似できる。ここでは開錠の記録も保ち、そこから先も同じ手順を使って実行を続ける。
-/

namespace Observer.Post

open Classical
abbrev Journal (E : Type) := Nat → Page E

structure Strategy (E : Type) where
  plan : Journal E → Nat → Rule E
  past : ∀ ⦃d e t⦄, (∀ i < t, d i = e i) → plan d t = plan e t

variable {E A : Type} {fin : Small E} {H : Hypotheses E} {p q : World E}
  {d e : Journal E} {B t n : Nat} {π : Strategy E}

/-- 過去の開錠と手紙の記録が手順通りである。 -/
def Played (π : Strategy E) (d : Journal E) (n : Nat) :=
  ∀ t < n, (π.plan d t).allows (d t)

/-- 現在までと両立するどの上限・街でも、許容される全ての遅延に応答できる。 -/
def Ready (fin : Small E) (H : Hypotheses E) (π : Strategy E) :=
  ∀ d n, Played π d n → ∀ B,
    Live fin B (fun p => H p ∧ ∀ t < n, Bounded fin B p (d t)) (π.plan d n)

def runs (fin : Small E) (π : Strategy E) : Records E (Page E) :=
  fun p d => (∀ t, (π.plan d t).allows (d t)) ∧ Uniform fin p d

private def blank (E : Type) : Page E := ⟨fun _ => 0, fun _ => 0⟩

private noncomputable def nextPage (fin : Small E) (p : World E) (rule : Rule E) : Page E :=
  if h : ∃ a, rule.allows a ∧ Prompt fin p a then h.choose else blank E

/-- n 晩の記録 d を保存し、以後は同じ手順に対して最速の配達を続ける。 -/
private noncomputable def resume (fin : Small E) (p : World E) (π : Strategy E)
    (d : Journal E) (n t : Nat) : Page E :=
  if t < n then d t else nextPage fin p (π.plan
    (fun i => if _h : i < t then resume fin p π d n i else blank E) t)
termination_by t

private theorem resume_old (before : t < n) : resume fin p π d n t = d t := by
  rw [resume, ite_eq_left before]

private theorem resume_next (after : n ≤ t) :
    resume fin p π d n t = nextPage fin p (π.plan (resume fin p π d n) t) := by
  rw [resume, ite_eq_right (Nat.not_lt.mpr after)]
  apply congrArg (nextPage fin p)
  apply π.past
  intro i hi
  exact dite_eq_left hi

private theorem continuation (ready : Ready fin H π) (hp : H p) (used : Played π d n)
    (ok : ∀ i < n, Bounded fin B p (d i)) : runs fin π p (resume fin p π d n) := by
  let e := resume fin p π d n
  have step (t : Nat) : (π.plan e t).allows (e t) ∧ Bounded fin B p (e t) := by
    induction t using Nat.strongRecOn with
    | ind t ih =>
      by_cases before : t < n
      · have same : π.plan e t = π.plan d t :=
          π.past fun _ hi => resume_old (Nat.lt_trans hi before)
        have entry : e t = d t := resume_old before
        rw [same, entry]
        exact ⟨used _ before, ok _ before⟩
      · have live := ready e t (fun i hi => (ih i hi).1) B
        have fast := live.prompt (p := p) ⟨hp, fun i hi => (ih i hi).2⟩
        have entry : e t = nextPage fin p (π.plan e t) := resume_next (Nat.le_of_not_lt before)
        rw [entry, nextPage, dite_eq_left fast]
        exact ⟨fast.choose_spec.1, fast.choose_spec.2.bounded B⟩
  exact ⟨fun i => (step i).1, B, fun i => (step i).2⟩

theorem strategy_copyable (ready : Ready fin H π) : Copyable H (runs fin π) := by
  constructor
  · intro p hp
    exact ⟨_, continuation (B := 0) (n := 0) (d := fun _ => blank E) ready hp
      (fun _ h => by omega) (fun _ h => by omega)⟩
  · intro p q d _ hq sub real t
    obtain ⟨used, B, ok⟩ := real
    let short := fun i : Fin (t+1) => d i.val
    have fits : Compatible q short := replay fin sub (fun i => (ok i.val).possible)
    obtain ⟨b, fits'⟩ := (finite_uniform (fin := fin) ⟨List.finRange _, List.mem_finRange⟩
      short).mpr fits
    have cont := continuation (n := t+1) (B := b) (d := d) ready hq (fun i _ => used i)
      (fun i hi => fits' ⟨i, hi⟩)
    exact ⟨_, cont, fun _ hi => (resume_old (Nat.lt_succ_of_le hi)).symm⟩

/-- 訂正回数については、自由な実験で達成できる保証は全て、あの固定の巡回でも達成できる。 -/
theorem rounds_optimal {r : Reporter (Page E) A} {f : World E → A}
    (ready : Ready fin H π) (learns : Correct (runs fin π) H f r)
    (cap : Budget (runs fin π) H r n) :
    ∃ a, Converges fin H f a ∧ AtMost fin H a n :=
  (exact_changes n).mpr fun _ _ chain => needed (strategy_copyable ready) learns cap chain

/-- ある実験手順で、真の場合には必ず有限記録で命題を裏付けられるとき、
    同じ命題には固定の巡回による検証法もある。 -/
theorem rounds_verify {F : Hypotheses E} (ready : Ready fin H π)
    (claim : ∀ p, H p → F p → ∀ d, runs fin π p d → ∃ t,
      ∀ q, H q → ∀ e, runs fin π q e → SamePrefix d e t → F q) :
    Verifiable fin H F := by
  apply verifiable_iff.mpr
  intro p q hp hq sub fp
  have copy := strategy_copyable ready
  obtain ⟨d, ok⟩ := copy.real p hp
  obtain ⟨t, cert⟩ := claim p hp fp d ok
  obtain ⟨e, valid, same⟩ := copy.copy hp hq sub ok t
  exact cert q hq e valid same

/-- 開錠を工夫しても、偶奇を当てるために必要な最悪時の訂正回数は減らない。 -/
theorem one_bit_adaptive {k : Nat} {small : Small (Fin n)} {plan : Strategy (Fin n)}
    {r : Reporter (Page (Fin n)) Bool} (ready : Ready small (fun _ => True) plan)
    (learns : Correct (runs small plan) (fun _ => True) oddCount r)
    (cap : Budget (runs small plan) (fun _ => True) r k) : n * (n-1) / 2 ≤ k :=
  (one_bit n k small).2.mp (rounds_optimal ready learns cap)

end Observer.Post
