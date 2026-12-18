import Observer.Evidence

/-!
# 鍵を使って何晩で街の法則が分かるか

ここから一つだけ定量的な約束を加える。y の全ての必要条件の鍵が開いた区間を
m(y) とする。m(y) から B 区間以内には y の手紙が届く。B は既知とする。
点灯の待ち時間も含めた上限で、郵便だけの所要時間ではない。

一晩ごとに街を同じ法則のもとで最初に戻し、局員の記憶だけを引き継ぐ。
-/

namespace Observer.Post

variable {E : Type} {p : World E} {a b : Page E}
abbrev Hypotheses (E : Type) := World E → Prop

/-- 今から机に向かう t 回目までに届いた手紙の記録が同じ。 -/
def SameBefore (a b : Page E) (t : Nat) :=
  ∀ x, a.arrival x < t ∨ b.arrival x < t → a.arrival x = b.arrival x

theorem SameBefore.swap {t : Nat} (h : SameBefore a b t) : SameBefore b a t :=
  fun x hx => (h x hx.symm).symm

/-- 未来の手紙は読めない。過去が同じなら、今回までに行った開錠も同じ。
    決定論的な手順の、実際に使う入出力だけを指定すればよい。 -/
structure Rule (E : Type) where
  allows : Page E → Prop
  causal : ∀ ⦃a b⦄, allows a → allows b → ∀ t, SameBefore a b t →
    ∀ x, a.key x ≤ t → a.key x = b.key x

def fixed (key : E → Nat) : Rule E where
  allows a := a.key = key
  causal := fun _ _ ha hb _ _ x _ => congrFun (ha.trans hb.symm) x

def Prompt (fin : Small E) (p : World E) (a : Page E) :=
  ∀ x, a.arrival x = earliest fin p a.key x

def Bounded (fin : Small E) (B : Nat) (p : World E) (a : Page E) : Prop :=
  ∃ slack : E → Nat, (∀ x, slack x ≤ B) ∧
    ∀ x, a.arrival x = earliest fin p a.key x + slack x

theorem Prompt.bounded {fin : Small E} (h : Prompt fin p a) (B : Nat) : Bounded fin B p a :=
  ⟨fun _ => 0, fun _ => Nat.zero_le _, h⟩

theorem Bounded.possible {fin : Small E} {B : Nat} (h : Bounded fin B p a) :
    Possible p a.key a.arrival := by
  obtain ⟨s, _, d⟩ := h
  exact (dates_iff fin p _ _).mpr (fun x => by rw [d]; omega)

/-- 到着し得ない手紙を待って止まる手順を除く。
    どの候補の街でも、どの許容遅延でも、一晩を最後まで進められる。 -/
def Live (fin : Small E) (B : Nat) (H : Hypotheses E) (π : Rule E) :=
  ∀ p, H p → ∀ slack : E → Nat, (∀ x, slack x ≤ B) →
    ∃ a, π.allows a ∧ ∀ x, a.arrival x = earliest fin p a.key x + slack x

theorem Live.prompt {fin : Small E} {B : Nat} {H : Hypotheses E} {π : Rule E}
    (ok : Live fin B H π) (hp : H p) : ∃ a, π.allows a ∧ Prompt fin p a :=
  ok p hp (fun _ => 0) (fun _ => Nat.zero_le _)

theorem fixed_live (fin : Small E) (B : Nat) (H : Hypotheses E) (key : E → Nat) :
    Live fin B H (fixed key) :=
  fun p _ slack _ => ⟨⟨key, fun x => earliest fin p key x + slack x⟩, rfl, fun _ => rfl⟩

def Unique (H : Hypotheses E) := ∀ p q, H p → H q → p = q

def After (fin : Small E) (B : Nat) (H : Hypotheses E) (a : Page E) : Hypotheses E :=
  fun p => H p ∧ Bounded fin B p a

/-- 量化の順序に注意。今晩の手順を選び、どの日記になっても、その後の
    手順を選び直せる。零晩で勝つとは、残る候補が高々一つということ。 -/
def Learns (fin : Small E) (B : Nat) : Nat → Hypotheses E → Prop
  | 0, H => Unique H
  | n+1, H => ∃ π : Rule E, Live fin B H π ∧
      ∀ a, π.allows a → Learns fin B n (After fin B H a)

/-- x の鍵だけを B+1 まで開けない。手紙の到着と開錠を比べれば x の行が読める。 -/
theorem read_row {fin : Small E} {B : Nat} {x : E}
    (plan : (fixed (hold x (B+1))).allows a) (ok : Bounded fin B p a) (y : E) :
    p x y ↔ B < a.arrival y := by
  change a.key = hold x (B+1) at plan
  obtain ⟨s, bound, d⟩ := ok
  rw [d, plan, hold_earliest]
  have := bound y
  split <;> simp_all <;> omega

theorem scan (fin : Small E) (B : Nat) (xs : List E) (H : Hypotheses E)
    (known : ∀ x, x ∉ xs → ∀ p q, H p → H q → ∀ y, p x y ↔ q x y) :
    Learns fin B xs.length H := by
  induction xs generalizing H with
  | nil =>
    intro p q hp hq
    apply World.ext
    exact funext fun x => funext fun y => propext (known x (by simp) p q hp hq y)
  | cons x xs ih =>
    refine ⟨_, fixed_live fin B H (hold x (B+1)), ?_⟩
    intro a used
    apply ih
    intro z hz p q hp hq y
    by_cases eq : z = x
    · subst z
      exact (read_row used hp.2 y).trans (read_row used hq.2 y).symm
    · exact known z (by simp [eq, hz]) p q hp.1 hq.1 y

theorem upper (fin : Small E) (B : Nat) (xs : List E) (all : ∀ x, x ∈ xs) :
    Learns fin B xs.length (fun _ => True) :=
  scan fin B xs _ (fun x hx => (hx (all x)).elim)

/-!
## まだ届かなかった手紙

ある時刻までに届くどの手紙についても、その必要条件が同じ二つの街を考える。
局員が途中で開錠手順を変える場合にも、両方の局員の記憶はそこまで一致する。
-/

section Causality

variable {fin : Small E} {π : Rule E} {q : World E} {s : E → Nat} {t : Nat}

private theorem no_later (ha : π.allows a) (hb : π.allows b)
    (da : ∀ x, a.arrival x = earliest fin p a.key x + s x)
    (db : ∀ x, b.arrival x = earliest fin q b.key x + s x)
    (past : SameBefore a b t) {x : E} (arrived : a.arrival x ≤ t)
    (agree : ∀ y, p y x ↔ q y x) : b.arrival x ≤ a.arrival x := by
  have le : earliest fin q b.key x ≤ earliest fin p a.key x := by
    apply (earliest_le _ _ _).mpr
    intro y h
    have bound := earliest_ge fin p a.key ((agree y).mpr h)
    have byTime : a.key y ≤ t := by rw [da] at arrived; omega
    rw [← π.causal ha hb t past y byTime]
    exact bound
  rw [da, db]
  omega

theorem same_history (ha : π.allows a) (hb : π.allows b)
    (da : ∀ x, a.arrival x = earliest fin p a.key x + s x)
    (db : ∀ x, b.arrival x = earliest fin q b.key x + s x)
    (agree : ∀ x, a.arrival x < t ∨ b.arrival x < t → ∀ y, p y x ↔ q y x) :
    SameBefore a b t := by
  induction t with
  | zero => intro x h; omega
  | succ n ih =>
    have past := ih (fun x h => agree x (by omega))
    intro x h
    have f := no_later ha hb da db past (x := x) (agree := agree x h)
    have g := no_later hb ha db da past.swap (x := x) (agree := fun y => (agree x h y).symm)
    omega

/-- 世界と遅れを固定すれば、フィードバックがあっても日記は一意。 -/
theorem single_outcome (ha : π.allows a) (hb : π.allows b)
    (da : ∀ x, a.arrival x = earliest fin p a.key x + s x)
    (db : ∀ x, b.arrival x = earliest fin p b.key x + s x) : a = b := by
  have past (n : Nat) : SameBefore a b n := same_history ha hb da db (fun _ _ _ => Iff.rfl)
  have ke : a.key = b.key :=
    funext fun x => π.causal ha hb _ (past (a.key x)) x (Nat.le_refl _)
  have ar : a.arrival = b.arrival := by
    funext x
    rw [da, db, ke]
  cases a
  cases b
  simp_all

end Causality

end Observer.Post
