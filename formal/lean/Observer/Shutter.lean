import Observer.Order

/-!
# 一度きりの夜

今度は局員の机で起こる出来事だけを半順序にする。時計が鳴ることもその一部。
鐘の直前に、それまで机に届いた全ての知らせを一枚に写す。
鐘が鳴ったという記憶を加えると、直後の一枚も得られる。

この章の「全ての写真」は、一人が実際に見た写真を指す場合と、
その人の位置で生じ得た写真の全体を指す場合とで、明確に区別する。
-/

namespace Observer.Shutter

variable {E : Type} {p q w : World E} {o d : Photo E} {t x y : E}

/-- 写真に、今の鐘が鳴ったことを加える。 -/
def after (d : Photo E) (t : E) : Photo E := fun z => d z ∨ z = t

structure Frame (p : World E) (t : E) (d : Photo E) : Prop where
  earlier : Cut p d
  fresh : ¬d t
  later : Cut p (after d t)

def past (p : World E) (t : E) : Photo E := fun z => p z t ∧ z ≠ t

theorem before_clock (p : World E) (t : E) : Frame p t (past p t) := by
  refine ⟨?_, fun h => h.2 rfl, ?_⟩
  · rintro x y xy ⟨yt, ne⟩
    exact ⟨p.trans xy yt, fun e => ne (p.anti yt (e ▸ xy))⟩
  · intro x y xy hy
    by_cases e : x = t
    · exact .inr e
    rcases hy with ⟨yt, _⟩ | rfl
    · exact .inl ⟨p.trans xy yt, e⟩
    · exact .inl ⟨xy, e⟩

theorem Frame.exactly (h : Frame w t d) (order : Linear w) : d = past w t := by
  funext x
  apply propext
  constructor
  · intro hx
    have no : ¬w t x := fun tx => h.fresh (h.earlier tx hx)
    exact ⟨(order x t).resolve_right no, fun e => h.fresh (e ▸ hx)⟩
  · rintro ⟨xt, ne⟩
    exact (h.later xt (.inr rfl)).resolve_right ne

abbrev Pages (E : Type) := E → Photo E
abbrev Collection (E : Type) := Photo E → Prop
def noneExtra (E : Type) : Collection E := fun _ => False

/-- o は局員自身の鐘の集合。r t はその鐘の直前の写真。
    extra は、後で検討する追加の読み取り位置（そこで得た写真の集合）。 -/
def Memory (p : World E) (o : Photo E) (r : Pages E) (extra : Collection E) :=
  ∃ w : World E, Inside p w ∧ Linear w ∧ (∀ t, o t → Frame w t (r t)) ∧
    ∀ d, extra d → Cut w d

def Matches (q : World E) (o : Photo E) (r : Pages E) (extra : Collection E) :=
  (∀ t, o t → Frame q t (r t)) ∧ ∀ d, extra d → Cut q d

/-- 日記が禁止しなかった順序を全て集める。同じ隙間に入った二点は両向きに残る。 -/
def allows (o : Photo E) (r : Pages E) (extra : Collection E) : Relation E := fun x y =>
  (∀ t, o t → (r t y → r t x) ∧ (after (r t) t y → after (r t) t x)) ∧
    ∀ d, extra d → d y → d x

variable {r : Pages E} {extra : Collection E}

theorem allows_chain : Chains (allows o r extra) := by
  intro x y z xy yz
  exact ⟨fun t ht => ⟨(xy.1 t ht).1 ∘ (yz.1 t ht).1, (xy.1 t ht).2 ∘ (yz.1 t ht).2⟩,
    fun d hd => xy.2 d hd ∘ yz.2 d hd⟩

theorem Matches.fits (h : Matches p o r extra) : Inside p (allows o r extra) :=
  fun _ _ xy => ⟨fun t ht => ⟨(h.1 t ht).earlier xy, (h.1 t ht).later xy⟩,
    fun d hd => h.2 d hd xy⟩

theorem Matches.transfer (h : Matches p o r extra) (fit : Inside q (allows o r extra)) :
    Matches q o r extra :=
  ⟨fun t ht => ⟨fun _ _ xy => ((fit xy).1 t ht).1, (h.1 t ht).fresh,
    fun _ _ xy => ((fit xy).1 t ht).2⟩, fun d hd _ _ xy => (fit xy).2 d hd⟩

theorem Memory.matches (h : Memory p o r extra) : Matches p o r extra := by
  obtain ⟨w, pw, _, clock, all⟩ := h
  have hw : Matches w o r extra := ⟨clock, all⟩
  exact hw.transfer (pw.trans hw.fits)

/-- 一つの夜の日記が別の法則でも実現できるかは、一枚ずつ調べれば十分。 -/
theorem replay (fin : Small E) (h : Memory p o r extra) :
    Memory q o r extra ↔ Inside q (allows o r extra) := by
  refine ⟨fun g => g.matches.fits, fun fit => ?_⟩
  obtain ⟨w, _, linear, clock, all⟩ := h
  have hw : Matches w o r extra := ⟨clock, all⟩
  have total : Linear (allows o r extra) := fun x y =>
    (linear x y).imp (fun h => hw.fits h) (fun h => hw.fits h)
  obtain ⟨v, qv, vu, lv⟩ := q.serialize fin allows_chain total fit
  exact ⟨v, qv, lv, hw.transfer vu⟩

theorem memory_iff (fin : Small E) (h : Memory p o r extra) :
    Memory q o r extra ↔ Matches q o r extra :=
  ⟨Memory.matches, fun m => (replay fin h).mpr m.fits⟩

/-- base はもともと知っていた法則。例えば鐘が鳴る順序を入れられる。
    真であると確定できる矢印は、日記を見ても base から一本も増えない。 -/
theorem certain (fin : Small E) {base : World E} (initial : Inside base p)
    (h : Memory p o r extra) :
    (∀ q : World E, Inside base q → Memory q o r extra → q x y) ↔ base x y :=
  ⟨fun cert => cert base (fun _ _ e => e)
    ((replay fin h).mpr (initial.trans h.matches.fits)), fun xy _ sub _ => sub xy⟩

theorem possible (fin : Small E) {base : World E} (initial : Inside base p)
    (h : Memory p o r extra) :
    (∃ q : World E, Inside base q ∧ Memory q o r extra ∧ q x y) ↔
      allows o r extra x y ∧ (x = y ∨ ¬base y x) := by
  constructor
  · rintro ⟨q, sub, mem, xy⟩
    by_cases back : base y x
    · exact ⟨mem.matches.fits xy, .inl (q.anti xy (sub back))⟩
    · exact ⟨mem.matches.fits xy, .inr back⟩
  · rintro ⟨xy, eq | nb⟩
    · exact ⟨p, initial, h, eq ▸ p.refl x⟩
    · obtain ⟨l, u, has⟩ := base.link_sandwich allows_chain (initial.trans h.matches.fits) nb xy
      exact ⟨_, l, (replay fin h).mpr u, has⟩

/-!
## 全ての可能な日記

ここからは一冊と両立する法則ではなく、書ける日記の集合が等しい法則を調べる。
-/

theorem Frame.realize (fin : Small E) (h : Frame p t d) :
    ∃ w : World E, Inside p w ∧ Linear w ∧ past w t = d := by
  let u : Relation E := fun x y => (d y → d x) ∧ (after d t y → after d t x)
  have chain : Chains u := fun _ _ _ xy yz => ⟨xy.1 ∘ yz.1, xy.2 ∘ yz.2⟩
  have total : Linear u := by
    intro x y
    by_cases hx : d x
    · exact .inl ⟨fun _ => hx, fun _ => .inl hx⟩
    by_cases hy : d y
    · exact .inr ⟨fun _ => hy, fun _ => .inl hy⟩
    by_cases ax : after d t x
    · exact .inl ⟨fun z => (hy z).elim, fun _ => ax⟩
    · exact .inr ⟨fun z => (hx z).elim, fun z => (ax z).elim⟩
  obtain ⟨w, pw, wu, linear⟩ := p.serialize fin chain total
    (fun _ _ xy => ⟨h.earlier xy, h.later xy⟩)
  have frame : Frame w t d :=
    ⟨fun _ _ xy => (wu xy).1, h.fresh, fun _ _ xy => (wu xy).2⟩
  exact ⟨w, pw, linear, (frame.exactly linear).symm⟩

theorem realize_cut (fin : Small E) (h : Cut p d) :
    ∃ w : World E, Inside p w ∧ Linear w ∧ Cut w d := by
  let u : Relation E := fun x y => d y → d x
  have total : Linear u := by
    intro x y
    by_cases hx : d x
    · exact .inl (fun _ => hx)
    · exact .inr (fun h => (hx h).elim)
  obtain ⟨w, pw, wu, linear⟩ :=
    p.serialize fin (u := u) (fun _ _ _ xy yz => xy ∘ yz) total (fun _ _ xy => h xy)
  exact ⟨w, pw, linear, fun _ _ xy => wu xy⟩

/-- 局員の位置からは両世界で全く同じ写真が撮れる。 -/
def Same (o : Photo E) (p q : World E) :=
  ∀ t, o t → ∀ d, Frame p t d ↔ Frame q t d

theorem Same.swap (same : Same o p q) : Same o q p :=
  fun t ht d => (same t ht d).symm

theorem Same.trans (left : Same o p q) (right : Same o q w) : Same o p w :=
  fun t ht d => (left t ht d).trans (right t ht d)

theorem Same.self (o : Photo E) (p : World E) : Same o p p := fun _ _ _ => Iff.rfl

private theorem one_direction (fin : Small E) (same : Same o p q)
    (h : Memory p o r (noneExtra E)) : Memory q o r (noneExtra E) :=
  (memory_iff fin h).mpr ⟨fun t ht => (same t ht _).mp (h.matches.1 t ht),
    fun _ impossible => impossible.elim⟩

private theorem extract_frame (fin : Small E)
    (equiv : ∀ r, Memory p o r (noneExtra E) → Memory q o r (noneExtra E))
    (ht : o t) (frame : Frame p t d) : Frame q t d := by
  obtain ⟨w, pw, linear, photo⟩ := frame.realize fin
  have h : Memory p o (past w) (noneExtra E) :=
    ⟨w, pw, linear, fun i _ => before_clock w i, fun _ no => no.elim⟩
  rw [← photo]
  exact (equiv _ h).matches.1 t ht

/-- 各時点で撮れる一枚の集合が一致すれば、共同で起こり得る日記も全て一致する。 -/
theorem same_diaries (fin : Small E) :
    Same o p q ↔ ∀ r, Memory p o r (noneExtra E) ↔ Memory q o r (noneExtra E) := by
  constructor
  · intro same _
    exact ⟨one_direction fin same, one_direction fin same.swap⟩
  · intro both t ht _
    exact ⟨extract_frame fin (fun r => (both r).mp) ht,
      extract_frame fin (fun r => (both r).mpr) ht⟩

end Observer.Shutter
