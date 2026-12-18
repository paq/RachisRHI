import Observer.Visible

/-!
# 鐘と鐘のあいだ

ある写真 d をどの隙間で撮ったかは、そこに写った鐘の集合で表せる。
二つの世界に同じ日記があり得るとき、日記に写らなかった違いはどこにあるのか。

同じ全日記を生む街から、隙間ごとに好きな街を一つ選んでよい。
その隙間に追加の読み取りを置いたときにあり得る写真を、選んだ通りに持つ街が作れる。
-/

namespace Observer.Shutter

variable {E : Type} {o d g : Photo E} {p q u v : World E} {x y z : E}

/-- 撮影済みの鐘の集合。鐘が順番に鳴るなら、これはその列の初期区間。 -/
def gap (o d : Photo E) : Photo E := fun t => o t ∧ d t

/-- y に必要な鐘の集合。y が初めて写り得る隙間を示す。 -/
def address (o : Photo E) (p : World E) (y : E) := gap o (fun t => p t y)

theorem Same.address_eq (same : Same o p q) (y : E) : address o p y = address o q y := by
  funext t
  exact propext ⟨fun ⟨ht,ty⟩ => ⟨ht, same.from_clock ht ty⟩,
    fun ⟨ht,ty⟩ => ⟨ht, same.swap.from_clock ht ty⟩⟩

/-- q では撮れるが p の矢印 x → y に反する写真は、この一つの隙間にしかない。 -/
theorem location (same : Same o p q) (xy : p x y)
    (cut : Cut q d) (dy : d y) (nx : ¬d x) : gap o d = address o p y := by
  have missing : ¬q x y := fun h => nx (cut h dy)
  rw [same.address_eq y]
  funext t
  apply propext
  constructor
  · rintro ⟨ht,dt⟩
    exact ⟨ht, (same.disputed xy missing ht).resolve_left (fun xt => nx (cut xt dt))⟩
  · rintro ⟨ht,ty⟩
    exact ⟨ht, cut ty dy⟩

private theorem follows (same : Same o p q) (xy : q x y) (t : E) (ht : o t) (tx : p t x) :
    p t y := same.swap.from_clock ht (q.trans (same.from_clock ht tx) xy)

/-- x → y が u にしかないとする。y → z が v にあり、y と z の隙間が異なるなら、
    その間の鐘が x → z を引き受ける。ここが継ぎ合わせの要点。 -/
private theorem across (hu : Same o p u) (hv : Same o p v) (xy : u x y) (yz : v y z)
    (diff : address o p y ≠ address o p z) : v x z := by
  by_cases edge : v x y
  · exact v.trans edge yz
  apply Classical.byContradiction
  intro miss
  apply diff
  funext t
  apply propext
  constructor
  · rintro ⟨ht, ty⟩
    exact ⟨ht, follows hv yz t ht ty⟩
  · rintro ⟨ht, tz⟩
    have xt : ¬v x t := fun h => miss (v.trans h (hv.from_clock ht tz))
    exact ⟨ht, hv.swap.from_clock ht
      (((hu.swap.trans hv).disputed xy edge ht).resolve_left xt)⟩

variable {choose : Photo E → World E}

/-- y の必要条件を、その最初の隙間に指定された世界から丸ごと取る。 -/
def splice (o : Photo E) (p : World E) (choose : Photo E → World E)
    (same : ∀ g, Same o p (choose g)) : World E where
  rel x y := choose (address o p y) x y
  refl x := (choose _).refl x
  trans := by
    intro x y z xy yz
    by_cases e : address o p y = address o p z
    · rw [e] at xy
      exact (choose _).trans xy yz
    · exact across (same _) (same _) xy yz e
  anti := by
    intro x y xy yx
    have eq : address o p x = address o p y := by
      funext t
      exact propext
        ⟨fun ⟨ht, tx⟩ => ⟨ht, follows (same _) xy t ht tx⟩,
         fun ⟨ht, ty⟩ => ⟨ht, follows (same _) yx t ht ty⟩⟩
    rw [eq] at yx
    exact (choose _).anti xy yx

theorem splice_preserves (same : ∀ g, Same o p (choose g)) :
    Same o p (splice o p choose same) :=
  interval.mpr ⟨fun _ _ xy => (same _).lower xy, fun _ _ xy => (interval.mp (same _)).2 xy⟩

/-- 隙間 g に、ほかの出来事を制約しない読み取りを一度置いたときの写真の集合が等しい。 -/
def SameAt (o g : Photo E) (u v : World E) :=
  ∀ d, gap o d = g → (Cut u d ↔ Cut v d)

theorem SameAt.swap (h : SameAt o g u v) : SameAt o g v u :=
  fun d hd => (h d hd).symm

theorem SameAt.trans (h : SameAt o g p u) (k : SameAt o g u v) : SameAt o g p v :=
  fun d hd => (h d hd).trans (k d hd)

private theorem preserve_cut (hu : Same o p u) (hv : Same o p v)
    (agree : ∀ y, address o p y = g → ∀ x, u x y ↔ v x y)
    (hd : gap o d = g) (cut : Cut u d) : Cut v d := by
  intro x y xy dy
  apply Classical.byContradiction
  intro nx
  have atY := location (hv.swap.trans hu) xy cut dy nx
  have place := (hv.address_eq y).trans (atY.symm.trans hd)
  exact nx (cut ((agree y place x).mpr xy) dy)

private theorem read_column (hu : Same o p u) (h : SameAt o g u v)
    (hy : address o p y = g) (xy : v x y) : u x y := by
  let photo := fun z => u z y
  have cut : Cut u photo := fun _ _ ab by' => u.trans ab by'
  have pos : gap o photo = g := (hu.address_eq y).symm.trans hy
  exact (h photo pos).mp cut xy (u.refl y)

/-- 一つの隙間であり得る写真を全部知ることは、その隙間を住所とする
    事象の必要条件を全て知ることと等価。 -/
theorem same_at_iff (hu : Same o p u) (hv : Same o p v) :
    SameAt o g u v ↔ ∀ y, address o p y = g → ∀ x, u x y ↔ v x y := by
  constructor
  · intro h y hy x
    exact ⟨read_column hv h.swap hy, read_column hu h hy⟩
  · intro agree d hd
    exact ⟨preserve_cut hu hv agree hd,
      preserve_cut hv hu (fun y hy x => (agree y hy x).symm) hd⟩

/-- 元の全日記を保ちながら、全ての隙間を独立に指定できる。 -/
theorem independent_gaps (same : ∀ g, Same o p (choose g)) :
    ∃ w, Same o p w ∧ ∀ g, SameAt o g w (choose g) := by
  refine ⟨splice o p choose same, splice_preserves same, fun g => ?_⟩
  apply (same_at_iff (splice_preserves same) (same g)).mpr
  intro y hy x
  change choose (address o p y) x y ↔ choose g x y
  rw [hy]

end Observer.Shutter
