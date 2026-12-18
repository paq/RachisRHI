import Observer.Knowledge

/-!
# 推理を書き直す回数

断言できるまで待つ代わりに、何度か推理を書き直してよいことにする。
答えは街そのものでも、街の性質や数値でもよい。

推理の訂正回数の最適値は、法則を弱めていく列に沿って正解が変わる回数の最大値。
どんな局員も、そうした列を一つずつ追わされる。逆に、日記と両立する最強の法則が
存在した時だけ答える局員は、一つの列に沿った変化しか経験しない。
-/

namespace Observer.Post

open Classical
variable {E A : Type} {fin : Small E} {H : Hypotheses E} {f : World E → A}
  {p q : World E} {s t n : Nat} {a : A} {d e : Diary E}

/-- none は発表を見送ること。前回発表した推理は消えない。 -/
structure Reporter (D A : Type) where
  say : (Nat → D) → Nat → Option A
  localOnly : ∀ ⦃d e t⦄, SamePrefix d e t → say d t = say e t

/-- 一頁に何を記録するかは、実験方法ごとに変えてよい。 -/
abbrev Records (E D : Type) := World E → (Nat → D) → Prop

variable {D : Type} {R : Records E D}

structure Copyable (H : Hypotheses E) (R : Records E D) : Prop where
  real : ∀ p, H p → ∃ d, R p d
  copy : ∀ ⦃p q d⦄, H p → H q → Inside q p → R p d → ∀ t, ∃ e, R q e ∧ SamePrefix d e t

def Correct (R : Records E D) (H : Hypotheses E) (f : World E → A) (r : Reporter D A) :=
  ∀ p, H p → ∀ d, R p d → ∃ s, ∀ t ≥ s, r.say d t = some (f p)

/-- 最後が時刻 t の発表 a で、少なくとも n 回の答えの変化があった証拠。
    列の途中に沈黙や以前の答えが何回入ってもよい。 -/
inductive Changes (v : Nat → Option A) : Nat → Nat → A → Prop where
  | first {t : Nat} {a : A} : v t = some a → Changes v 0 t a
  | revise {n s : Nat} {a : A} {t : Nat} {b : A} : Changes v n s a → s < t → a ≠ b → v t = some b →
      Changes v (n+1) t b

/-- 許された街の中で、依存を消すたびに答えが変わる列。 -/
inductive Descent (H : Hypotheses E) (f : World E → A) : Nat → World E → Prop where
  | first {p : World E} : H p → Descent H f 0 p
  | remove {n : Nat} {p q : World E} : Descent H f n p → H q → Inside q p → f p ≠ f q →
      Descent H f (n+1) q

theorem Descent.member (c : Descent H f n p) : H p := by cases c <;> assumption

section AnyExperiment

variable {r : Reporter D A} {d e : Nat → D}

theorem Changes.transfer (c : Changes (r.say d) n t a) (same : SamePrefix d e t) :
    Changes (r.say e) n t a := by
  induction c with
  | first said => exact .first ((r.localOnly same).symm.trans said)
  | revise _ later diff said ih =>
    exact .revise (ih (same.shorten (Nat.le_of_lt later))) later diff
      ((r.localOnly same).symm.trans said)

/-- 任意の局員に、指定した変化の列を辿らせる。
    一回ごとに世界を取り替える必要はない。最後の街の一冊の日記が全発表を実現する。 -/
theorem force_changes (copy : Copyable H R) (ok : Correct R H f r) (chain : Descent H f n p) :
    ∃ d, R p d ∧ ∃ t, Changes (r.say d) n t (f p) := by
  induction chain with
  | @first p hp =>
    obtain ⟨d, h⟩ := copy.real p hp
    obtain ⟨t, stable⟩ := ok p hp d h
    exact ⟨d, h, t, .first (stable t (Nat.le_refl _))⟩
  | @remove n p q old hq sub diff ih =>
    obtain ⟨d, real, t, story⟩ := ih
    obtain ⟨e, possible, same⟩ := copy.copy old.member hq sub real t
    obtain ⟨s, stable⟩ := ok q hq e possible
    exact ⟨e, possible, max (t+1) s,
      .revise (story.transfer same) (by omega) diff (stable _ (Nat.le_max_right _ _))⟩

def Budget (R : Records E D) (H : Hypotheses E) (r : Reporter D A) (k : Nat) :=
  ∀ p, H p → ∀ d, R p d → ∀ n t a, Changes (r.say d) n t a → n ≤ k

theorem needed {k : Nat} (copy : Copyable H R) (ok : Correct R H f r)
    (bound : Budget R H r k) (chain : Descent H f n p) : n ≤ k := by
  obtain ⟨d, real, t, story⟩ := force_changes copy ok chain
  exact bound p chain.member d real n t (f p) story

end AnyExperiment

def rounds (fin : Small E) : Records E (E → E → Nat) :=
  fun p d => Uniform fin p (roundBook d)

theorem rounds_copyable : Copyable H (rounds fin) :=
  ⟨fun p _ => realizable fin p, fun _ _ _ _ _ sub ok => (approximable_iff ok).mpr sub⟩

abbrev Converges (fin : Small E) := Correct (rounds fin) (A := A)
abbrev AtMost (fin : Small E) := Budget (rounds fin) (A := A)

/-- 全候補の矢印を全て含む候補。途中では存在しないこともある。 -/
def Strongest (fin : Small E) (H : Hypotheses E) (d : Diary E) (t : Nat) (p : World E) :=
  H p ∧ Through fin p d t ∧ ∀ q, H q → Through fin q d t → Inside q p

theorem Strongest.transfer (h : Strongest fin H d t p) (same : SamePrefix d e t) :
    Strongest fin H e t p :=
  ⟨h.1, h.2.1.transfer same, fun q hq ok => h.2.2 q hq (ok.transfer same.swap)⟩

theorem Strongest.later (first : Strongest fin H d s p)
    (later : Strongest fin H d t q) (time : s ≤ t) : Inside q p :=
  first.2.2 q later.1 (later.2.1.shorten time)

theorem Strongest.unique (h : Strongest fin H d t p) (k : Strongest fin H d t q) : p = q := by
  apply World.ext
  exact funext fun _ => funext fun _ => propext
    ⟨fun xy => k.later h (Nat.le_refl _) xy, fun xy => h.later k (Nat.le_refl _) xy⟩

noncomputable def report (fin : Small E) (H : Hypotheses E) (f : World E → A) :
    Reporter (E → E → Nat) A where
  say d t := if h : ∃ p, Strongest fin H d t p then some (f h.choose) else none
  localOnly := by
    intro d e t same
    split <;> split
    · rename_i h k
      rw [(h.choose_spec.transfer same).unique k.choose_spec]
    · rename_i h k
      exact (k ⟨_, h.choose_spec.transfer same⟩).elim
    · rename_i h k
      exact (h ⟨_, k.choose_spec.transfer same.swap⟩).elim
    · rfl

theorem report_iff :
    (report fin H f).say d t = some a ↔ ∃ p, Strongest fin H d t p ∧ f p = a := by
  simp only [report]
  split
  · rename_i h
    exact ⟨fun eq => ⟨_, h.choose_spec, Option.some.inj eq⟩,
      fun ⟨_, k, eq⟩ => by rw [h.choose_spec.unique k, eq]⟩
  · rename_i h
    exact ⟨(fun e => by cases e), fun ⟨_, k, _⟩ => (h ⟨_, k⟩).elim⟩

theorem report_converges : Converges fin H f (report fin H f) := by
  intro p hp d hd
  obtain ⟨s, stable⟩ := stable_candidates hd
  exact ⟨s, fun t ts => report_iff.mpr ⟨p,
    ⟨hp, restrict hd t, fun q _ hq => (stable t ts q).mp hq⟩, rfl⟩⟩

theorem explain_changes (c : Changes ((report fin H f).say d) n t a) :
    ∃ p, Strongest fin H d t p ∧ f p = a ∧ Descent H f n p := by
  induction c with
  | first said =>
    obtain ⟨p, top, eq⟩ := report_iff.mp said
    exact ⟨p, top, eq, .first top.1⟩
  | revise _ later diff said ih =>
    obtain ⟨p, first, ea, chain⟩ := ih
    obtain ⟨q, last, eb⟩ := report_iff.mp said
    exact ⟨q, last, eb, .remove chain last.1 (first.later last (Nat.le_of_lt later))
      (by rwa [ea, eb])⟩

/-- 答えの型も予備知識も任意。訂正を k 回以内に抑えるための必要十分条件。 -/
theorem exact_changes (k : Nat) :
    (∃ r, Converges fin H f r ∧ AtMost fin H r k) ↔
    ∀ n p, Descent H f n p → n ≤ k := by
  constructor
  · rintro ⟨r, learns, bound⟩ n p chain
    exact needed rounds_copyable learns bound chain
  · intro cap
    refine ⟨report fin H f, report_converges, fun _ _ _ _ n _ _ story => ?_⟩
    obtain ⟨p, _, _, chain⟩ := explain_changes story
    exact cap n p chain

end Observer.Post
