import Rhi.HostOrder

/-!
# 時間順に記録した完了報告の整合性

一点ずつ完了か保留かを調べる。呼び出しは重ならないものとし、同じデバイスの
固定した履歴の上で信号とフェンスは単調に進む。保留の後に完了してよい。

矛盾とは、以前の完了報告だけで既に完了が保証されている点に対する保留報告である。
そのような矛盾は必ず、元の順序のまま最大三件の記録で示せる。
-/

namespace Rhi.Retirement

variable {P : Type}

inductive Report (P : Type) where
  | complete (x : P)
  | pending (x : P)
  deriving Repr, DecidableEq

def State.Before (a b : State P) :=
  (∀ x, a.signal x → b.signal x) ∧ (∀ x, a.cleared x → b.cleared x)

theorem State.Before.refl (s : State P) : s.Before s := ⟨fun _ => id, fun _ => id⟩

theorem State.Before.trans {s t u : State P} (h : s.Before t) (k : t.Before u) : s.Before u :=
  ⟨fun x hx => k.1 x (h.1 x hx), fun x hx => k.2 x (h.2 x hx)⟩

variable (m : Retirement P)

def Reports (s : State P) : Report P → Prop
  | .complete x => m.Complete s x
  | .pending x => ¬m.Complete s x

/-- 各報告を説明する時点を一つずつ選ぶ。異なる報告が同じ時点にあってもよい。 -/
def Explains (s : State P) : List (Report P) → Prop
  | [] => True
  | r :: rs => ∃ t, s.Before t ∧ m.Possible t ∧ m.Reports t r ∧ Explains t rs

def Consistent (log : List (Report P)) := m.Explains (m.least []) log

theorem Explains.earlier {m : Retirement P} {s t : State P} {log : List (Report P)}
    (run : m.Explains t log) (st : s.Before t) : m.Explains s log := by
  cases log with
  | nil => trivial
  | cons r rs =>
    obtain ⟨u, tu, rest⟩ := run
    exact ⟨u, st.trans tu, rest⟩

theorem Explains.sublist {m : Retirement P} {s : State P} {log part : List (Report P)}
    (run : m.Explains s log) (subset : part.Sublist log) : m.Explains s part := by
  induction subset generalizing s with
  | slnil => trivial
  | cons r _ ih =>
    obtain ⟨t, st, _, _, rest⟩ := run
    exact (ih rest).earlier st
  | cons_cons r _ ih =>
    obtain ⟨t, st, ok, first, rest⟩ := run
    exact ⟨t, st, ok, first, ih rest⟩

/-- 既に確認した完了点を持ち回る。保留を将来への制約としては記憶しない。 -/
def checkFrom (seen : List P) : List (Report P) → Bool
  | [] => true
  | .complete x :: rs => checkFrom (x :: seen) rs
  | .pending x :: rs => !m.proves seen x && checkFrom seen rs

def acceptsLog (log : List (Report P)) := m.checkFrom [] log

theorem check_iff (ht : m.trace.Generated) (seen : List P) (log : List (Report P)) :
    m.checkFrom seen log ↔ m.Explains (m.least seen) log := by
  induction log generalizing seen with
  | nil => simp [checkFrom, Explains]
  | cons r rs ih =>
    have seenAt {t : State P} (before : (m.least seen).Before t) : m.All t seen := by
      intro y hy
      have old := m.least_all seen y hy
      exact ⟨before.1 y old.1, fun g hg => before.2 g (old.2 g hg)⟩
    cases r with
    | complete x =>
      rw [checkFrom, ih]
      constructor
      · intro tail
        let t := m.least (x :: seen)
        have ok := m.least_possible ht (x :: seen)
        have all := m.least_all (x :: seen)
        exact ⟨t, m.least_le ok (fun y hy => all y (List.mem_cons_of_mem _ hy)),
          ok, all x List.mem_cons_self, tail⟩
      · rintro ⟨t, st, ok, yes, tail⟩
        apply tail.earlier
        apply m.least_le ok
        intro y hy
        rcases List.mem_cons.mp hy with rfl | mem
        · exact yes
        · exact seenAt st y mem
    | pending x =>
      rw [checkFrom, Bool.and_eq_true_iff, Bool.not_eq_true', ← Bool.not_eq_true,
        m.proves_iff, ih]
      constructor
      · exact fun ⟨no, tail⟩ =>
          ⟨_, .refl _, m.least_possible ht seen, no, tail⟩
      · rintro ⟨t, st, ok, no, tail⟩
        exact ⟨fun h => no ((m.inference ht seen x).mp (m.proves_iff.mpr h) t ok (seenAt st)),
          tail.earlier st⟩

theorem accepts_iff (ht : m.trace.Generated) (log : List (Report P)) :
    m.acceptsLog log ↔ m.Consistent log := m.check_iff ht [] log

private def remember (seen : List P) : Report P → List P
  | .complete x => x :: seen
  | .pending _ => seen

private theorem remembered {x : P} (seen : List P) (rs : List (Report P)) :
    x ∈ rs.foldl remember seen ↔ x ∈ seen ∨ Report.complete x ∈ rs := by
  induction rs generalizing seen with
  | nil => simp
  | cons r rs ih =>
    cases r <;> simp [remember, ih, or_assoc, or_left_comm]

private theorem conflict (seen : List P) (rs : List (Report P)) :
    ¬m.checkFrom seen rs ↔ ∃ pre x post, rs = pre ++ .pending x :: post ∧
      m.proves (pre.foldl remember seen) x := by
  constructor
  · induction rs generalizing seen with
    | nil => simp [checkFrom]
    | cons r rs ih =>
      intro fail
      have later (h : ¬m.checkFrom (remember seen r) rs) :
          ∃ pre x post, r :: rs = pre ++ .pending x :: post ∧
            m.proves (pre.foldl remember seen) x := by
        obtain ⟨pre, x, post, eq, proof⟩ := ih _ h
        exact ⟨r :: pre, x, post, congrArg (List.cons r) eq, proof⟩
      cases r with
      | complete x => exact later fail
      | pending x =>
        by_cases forced : m.proves seen x
        · exact ⟨[], x, rs, rfl, forced⟩
        · exact later (by simpa [checkFrom, forced, remember] using fail)
  · rintro ⟨pre, x, post, rfl, proof⟩
    induction pre generalizing seen with
    | nil => simp [checkFrom, show m.proves seen x from proof]
    | cons r pre ih =>
      have fail := ih (remember seen r) proof
      cases r <;> simp [checkFrom, remember] at fail ⊢
      · exact fail
      · intro _
        exact fail

/-- 矛盾の証拠。保留報告より前に、それを否定する完了報告が最大二件あればよい。 -/
theorem inconsistent_iff (ht : m.trace.Generated) (rs : List (Report P)) :
    ¬m.Consistent rs ↔ ∃ pre x post, rs = pre ++ .pending x :: post ∧
      ∃ a b, Report.complete a ∈ pre ∧ Report.complete b ∈ pre ∧ m.proves [a,b] x := by
  rw [← m.accepts_iff ht, acceptsLog, m.conflict]
  constructor
  · rintro ⟨pre, x, post, eq, h⟩
    obtain ⟨a, ha, b, hb, ab⟩ := (m.two_suffice ht _ _).mp h
    exact ⟨pre, x, post, eq, a, b,
      (remembered _ _).mp ha |>.resolve_left (by simp),
      (remembered _ _).mp hb |>.resolve_left (by simp), ab⟩
  · rintro ⟨pre, x, post, eq, a, b, ha, hb, h⟩
    exact ⟨pre, x, post, eq, (m.two_suffice ht _ _).mpr
      ⟨a, (remembered _ _).mpr (.inr ha), b, (remembered _ _).mpr (.inr hb), h⟩⟩

private theorem keep_two {α : Type} {a b : α} {xs : List α} (ha : a ∈ xs) (hb : b ∈ xs) :
    ∃ ys : List α, ys.Sublist xs ∧ ys.length ≤ 2 ∧ a ∈ ys ∧ b ∈ ys := by
  induction xs with
  | nil => simp at ha
  | cons x xs ih =>
    rcases List.mem_cons.mp ha with ax | ma <;> rcases List.mem_cons.mp hb with bx | mb
    · exact ⟨[x], (List.nil_sublist xs).cons_cons _, by simp [ax,bx]⟩
    · exact ⟨[x,b], (List.singleton_sublist.mpr mb).cons_cons _, by simp [ax]⟩
    · exact ⟨[x,a], (List.singleton_sublist.mpr ma).cons_cons _, by simp [bx]⟩
    · obtain ⟨ys, sub, rest⟩ := ih ma mb
      exact ⟨ys, sub.cons _, rest⟩

/-- どれだけ長い記録でも、順序を保った高々三件の部分列を全て調べれば十分。 -/
theorem three_reports (ht : m.trace.Generated) (rs : List (Report P)) :
    ¬m.Consistent rs ↔ ∃ small, small.Sublist rs ∧ small.length ≤ 3 ∧ ¬m.Consistent small := by
  constructor
  · intro fail
    obtain ⟨pre, x, post, rfl, a, b, ha, hb, forced⟩ := (m.inconsistent_iff ht rs).mp fail
    obtain ⟨ys, sub, len, ma, mb⟩ := keep_two ha hb
    refine ⟨ys ++ [.pending x], sub.append ((List.nil_sublist post).cons_cons _), ?_,
      (m.inconsistent_iff ht _).mpr ⟨ys, x, [], rfl, a, b, ma, mb, forced⟩⟩
    simp [len]
  · rintro ⟨_, sub, _, fail⟩ run
    exact fail (Explains.sublist run sub)

/-- 追加の回収条件がないとき、後続の完了を先に見てから先行点の保留を見たら矛盾。 -/
theorem signal_pair {t : Trace P} (ht : t.Generated) (x y : P) :
    (Retirement.mk t (fun _ => false)).Consistent [.complete y, .pending x] ↔
      ¬t.before x y := by
  rw [← accepts_iff _ ht]
  simp [acceptsLog, checkFrom, proves, guard]

theorem consistent_pairs {rs : List (Report P)} (ok : m.Consistent rs) :
    rs.Pairwise (fun a b => m.Consistent [a,b]) := by
  induction rs with
  | nil => exact .nil
  | cons r rs ih =>
    exact List.pairwise_cons.mpr
      ⟨fun _ mem => Explains.sublist ok ((List.singleton_sublist.mpr mem).cons_cons _),
        ih (Explains.sublist ok ((List.Sublist.refl _).cons _))⟩

/-- 一点からの含意だけで検査できることと、二件ずつ照合すればよいことは同値。
    左辺は一時点での完了集合の性質、右辺は時間をまたいだ記録の性質。 -/
theorem order_iff_pairs (ht : m.trace.Generated) :
    (∃ r, m.Represents r) ↔
      ∀ rs : List (Report P), m.Consistent rs ↔ rs.Pairwise (fun a b => m.Consistent [a,b]) := by
  rw [m.order_iff ht]
  constructor
  · intro simple rs
    refine ⟨m.consistent_pairs, ?_⟩
    intro pairs
    apply Classical.byContradiction
    intro fail
    obtain ⟨pre, x, post, rfl, a, b, ha, hb, forced⟩ := (m.inconsistent_iff ht rs).mp fail
    obtain ⟨y, hy, one⟩ := m.single_witness ht simple forced
    have mem : Report.complete y ∈ pre := by
      simp only [List.mem_cons, List.not_mem_nil, or_false] at hy
      rcases hy with rfl | rfl <;> assumption
    have ok := (List.pairwise_append.mp pairs).2.2 _ mem _ List.mem_cons_self
    have accepted := (m.accepts_iff ht _).mpr ok
    simp [acceptsLog, checkFrom, one] at accepted
  · intro pairs mixed
    obtain ⟨a, b, x, both, noA, noB⟩ := m.mixed_witness ht mixed
    have all := pairs [.complete b, .complete a, .pending x]
    simp [← m.accepts_iff ht, acceptsLog, checkFrom, both, noA, noB,
      List.pairwise_cons] at all

end Rhi.Retirement
