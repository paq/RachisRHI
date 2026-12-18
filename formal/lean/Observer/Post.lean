import Observer.Order

/-!
# 川向こうの郵便局

ある窓が一度だけ変わり、その知らせが必ず一度だけ届く。配達には上限がない。
郵便局員は区切り n ごとに、届いた手紙を帳面に写し、その回の鍵を開ける。
開錠は点灯の許可。鍵が開くのが遅ければ、点灯もその後の出来事も遅くなる。

局員が知るのは、自分の開錠記録と、どの区切りの間にどの手紙が届いたか。
窓の現地時刻も、同じ区間に入った手紙の到着順も記録しない。
-/

namespace Observer.Post

inductive Event (E : Type) where
  | desk (n : Nat)
  | light (x : E)
  | letter (x : E)

open Event
variable {E : Type}

/-- 時計も局員も同じ実行 w の中にいる。d x = n は局員の第 n 回の行動の後、
    次の行動より前に x の手紙が届いたことを表す。 -/
structure Night (p : World E) (key d : E → Nat) (w : World (Event E)) : Prop where
  linear : Linear w
  clock : ∀ i j, w (.desk i) (.desk j) ↔ i ≤ j
  law : ∀ ⦃x y⦄, p x y → w (.light x) (.light y)
  unlock : ∀ x, w (.desk (key x)) (.light x)
  travel : ∀ x, w (.light x) (.letter x)
  memory : ∀ x n, w (.desk n) (.letter x) ↔ n ≤ d x

def Possible (p : World E) (key d : E → Nat) : Prop :=
  ∃ w, Night p key d w

/-- 開錠より先に届いた手紙は、その窓を必要条件とすることができない。 -/
def Fits (p : World E) (key d : E → Nat) :=
  ∀ ⦃x y⦄, p x y → key x ≤ d y

theorem necessary {p : World E} {key d : E → Nat} (h : Possible p key d) : Fits p key d := by
  obtain ⟨w, night⟩ := h
  intro x y hxy
  exact (night.memory y (key x)).mp
    (w.trans (night.unlock x) (w.trans (night.law hxy) (night.travel y)))

/-!
逆向きの証明では、各窓が変わる時刻 f を選び、一晩の全順序を組み立てる。
区間内では、机の仕事、点灯、配達の順に並べる。同種の出来事の同点は
法則 p の任意の線形拡張 l で解く。この並べ方は存在証明のための一例。
-/

private def stamp (f d : E → Nat) : Event E → Nat
  | .desk n => 3*n
  | .light x => 3*f x + 1
  | .letter x => 3*d x + 2

private def tie (l : World E) : Relation (Event E)
  | .desk n, .desk m => n ≤ m
  | .light x, .light y | .letter x, .letter y => l x y
  | _, _ => False

private theorem tie_trans (l : World E) : Chains (tie l) := by
  intro x y z
  cases x <;> cases y <;> cases z <;> simp only [tie, false_implies, implies_true]
  · exact Nat.le_trans
  · exact fun h k => l.trans h k
  · exact fun h k => l.trans h k

private def build (l : World E) (f d : E → Nat) : World (Event E) where
  rel x y := stamp f d x ≤ stamp f d y ∧ (stamp f d x = stamp f d y → tie l x y)
  refl x := by
    refine ⟨Nat.le_refl _, fun _ => ?_⟩
    cases x with
    | desk n => exact Nat.le_refl _
    | light a | letter a => exact l.refl a
  trans := by
    rintro x y z ⟨a,b⟩ ⟨c,e⟩
    exact ⟨Nat.le_trans a c, fun hz => tie_trans l (b (by omega)) (e (by omega))⟩
  anti := by
    rintro x y ⟨a,b⟩ ⟨c,e⟩
    have h := b (Nat.le_antisymm a c)
    have k := e (Nat.le_antisymm c a)
    cases x <;> cases y <;> simp only [tie] at h k <;> try contradiction
    · exact congrArg _ (Nat.le_antisymm h k)
    · exact congrArg _ (l.anti h k)
    · exact congrArg _ (l.anti h k)

private theorem build_linear {l : World E} (hl : Linear l) (f d : E → Nat) :
    Linear (build l f d) := by
  intro x y
  rcases Nat.lt_trichotomy (stamp f d x) (stamp f d y) with h | h | h
  · exact .inl ⟨Nat.le_of_lt h, fun eq => (Nat.ne_of_lt h eq).elim⟩
  · have tied : tie l x y ∨ tie l y x := by
      cases x <;> cases y <;> simp only [stamp] at h <;> try omega
      · exact Nat.le_total _ _
      · exact hl _ _
      · exact hl _ _
    exact tied.imp (fun ht => ⟨Nat.le_of_eq h, fun _ => ht⟩)
      (fun ht => ⟨Nat.le_of_eq h.symm, fun _ => ht⟩)
  · exact .inr ⟨Nat.le_of_lt h, fun eq => (Nat.ne_of_lt h eq).elim⟩

theorem realize (fin : Small E) (p : World E) (key d f : E → Nat)
    (gates : ∀ x, key x ≤ f x) (routes : ∀ x, f x ≤ d x)
    (ordered : ∀ ⦃x y⦄, p x y → f x ≤ f y) : Possible p key d := by
  obtain ⟨l, pl, linear⟩ := p.extend fin
  refine ⟨build l f d, build_linear linear f d, ?_, ?_, ?_, ?_, ?_⟩
  · intro i j
    simp only [build, stamp, tie]
    omega
  · intro x y xy
    exact ⟨by simp only [stamp]; have := ordered xy; omega, fun _ => pl xy⟩
  · intro x
    simp only [build, stamp, tie]
    have := gates x
    omega
  · intro x
    simp only [build, stamp, tie]
    have := routes x
    omega
  · intro x n
    simp only [build, stamp, tie]
    omega

section Earliest

variable (fin : Small E) (p : World E) (key : E → Nat)

open Classical in
private noncomputable def causes (x : E) : List E :=
  (Classical.choose fin).filter (fun y => decide (p y x))

private theorem mem_causes {x y : E} : y ∈ causes fin p x ↔ p y x := by
  simp [causes, Classical.choose_spec fin y]

private theorem has_cause (x : E) : causes fin p x ≠ [] :=
  List.ne_nil_of_mem ((mem_causes fin p).mpr (p.refl x))

/-- x が依存する窓のうち、鍵が最後に開くものを一つ選ぶ。 -/
noncomputable def lastKey (x : E) : E :=
  (causes fin p x).maxOn key (has_cause fin p x)

/-- 可能な最速の到着区間。実際の配達記録からは直接読めない。 -/
noncomputable def earliest (x : E) := key (lastKey fin p key x)

theorem last_cause (x : E) : p (lastKey fin p key x) x :=
  (mem_causes fin p).mp List.maxOn_mem

theorem earliest_ge {x y : E} (xy : p x y) : key x ≤ earliest fin p key y :=
  List.le_apply_maxOn_of_mem ((mem_causes fin p).mpr xy)

theorem earliest_le {x : E} {n : Nat} :
    earliest fin p key x ≤ n ↔ ∀ y, p y x → key y ≤ n :=
  ⟨fun h _ xy => Nat.le_trans (earliest_ge fin p key xy) h,
   fun h => h _ (last_cause fin p key x)⟩

theorem earliest_mono {x y : E} (xy : p x y) :
    earliest fin p key x ≤ earliest fin p key y :=
  earliest_ge fin p key (p.trans (last_cause fin p key x) xy)

include fin in
/-- 日記の完全な特徴づけ。各窓の下限を別々に満たせば、一晩で同時に実現できる。 -/
theorem possible_iff (d : E → Nat) : Possible p key d ↔ Fits p key d := by
  refine ⟨necessary, fun fits => realize fin p key d (earliest fin p key) ?_ ?_ ?_⟩
  · exact fun x => earliest_ge fin p key (p.refl x)
  · exact fun x => fits (last_cause fin p key x)
  · exact fun _ _ xy => earliest_mono fin p key xy

theorem dates_iff (d : E → Nat) :
    Possible p key d ↔ ∀ x, earliest fin p key x ≤ d x := by
  rw [possible_iff fin]
  exact ⟨fun fits x => fits (last_cause fin p key x),
         fun h _ y xy => Nat.le_trans (earliest_ge fin p key xy) (h y)⟩

theorem earliest_possible : Possible p key (earliest fin p key) :=
  (dates_iff fin p key _).mpr (fun _ => Nat.le_refl _)

end Earliest

end Observer.Post
