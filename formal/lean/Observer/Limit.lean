import Observer.Game

/-!
# もう正解したと、いつ分かるのか

全ての晩に共通の有限の遅延上限がある。ただし、局員はその値を知らない。
同じ数が全ての晩で通用するという仮定は、ここで本質的になる。
-/

namespace Observer.Post

open Classical
variable {E I : Type} {fin : Small E} {p q : World E}

def Uniform (fin : Small E) (p : World E) (book : I → Page E) :=
  ∃ B, ∀ i, Bounded fin B p (book i)

private theorem product_small (f : Small I) (g : Small E) : Small (I × E) := by
  obtain ⟨xs, hx⟩ := f
  obtain ⟨ys, hy⟩ := g
  refine ⟨xs.flatMap (fun i => ys.map (i, ·)), ?_⟩
  rintro ⟨i,x⟩
  exact List.mem_flatMap.mpr ⟨i, hx i, List.mem_map.mpr ⟨x, hy x, rfl⟩⟩

/-- 有限の日記だけ見れば、未知の有限上限があることと、上限を一切課さないことは同じ。 -/
theorem finite_uniform (short : Small I) (book : I → Page E) :
    Uniform fin p book ↔ Compatible p book := by
  constructor
  · rintro ⟨_, ok⟩ i
    exact (ok i).possible
  · intro ok
    obtain ⟨items, listAll⟩ := product_small short fin
    let slack (i : I) (x : E) := (book i).arrival x - earliest fin p (book i).key x
    let days := 0 :: items.map (fun ix => slack ix.1 ix.2)
    refine ⟨days.max (by simp [days]), fun i => ⟨slack i, ?_, ?_⟩⟩
    · intro x
      apply List.le_max_of_mem
      exact List.mem_cons.mpr (.inr (List.mem_map.mpr ⟨(i,x), listAll _, rfl⟩))
    · intro x
      have bound := (dates_iff fin p _ _).mp (ok i) x
      exact (Nat.add_sub_of_le bound).symm

/-- 第 t 周で窓 x の鍵だけを t+1 まで遅らせた晩の、各手紙の到着区間。 -/
abbrev Diary (E : Type) := Nat → E → E → Nat

noncomputable def roundBook (d : Diary E) (i : Nat × E) : Page E :=
  ⟨hold i.2 (i.1+1), d i.1 i.2⟩

noncomputable def prefixBook (d : Diary E) (t : Nat) (i : Fin (t+1) × E) : Page E :=
  roundBook d (i.1.val, i.2)

def Through (fin : Small E) (p : World E) (d : Diary E) (t : Nat) :=
  Uniform fin p (prefixBook d t)

/-- t 周目までに一度も否定されなかった仮説。推理の途中では半順序とは限らない。 -/
def Guess (d : Diary E) (t : Nat) : Relation E :=
  fun x y => ∀ i ≤ t, i < d i x y

variable {d : Diary E} {t : Nat}

theorem restrict (h : Uniform fin p (roundBook d)) (t : Nat) : Through fin p d t := by
  obtain ⟨B, ok⟩ := h
  exact ⟨B, fun i => ok (i.1.val, i.2)⟩

theorem through_iff :
    Through fin p d t ↔ Compatible p (prefixBook d t) :=
  finite_uniform (product_small ⟨List.finRange _, List.mem_finRange⟩ fin) _

/-- 推理の途中、一つの矢印を残す基準にも過不足がない。 -/
theorem guess_iff (ok : Through fin p d t) (x y : E) :
    Guess d t x y ↔ ∃ q, Through fin q d t ∧ q x y := by
  simp only [through_iff]
  rw [not_ruled_out fin (through_iff.mp ok)]
  constructor
  · intro g i
    change hold i.2 (i.1.val+1) x ≤ d i.1.val i.2 y
    unfold hold
    split
    · rename_i eq
      rw [← eq]
      exact g _ (Nat.le_of_lt_succ i.1.isLt)
    · exact Nat.zero_le _
  · intro h i hi
    have step := h (⟨i, Nat.lt_succ_of_le hi⟩, x)
    change hold x (i+1) x ≤ d i x y at step
    simp [hold] at step
    exact step

theorem settles (h : Uniform fin p (roundBook d)) :
    ∃ t, ∀ n ≥ t, Guess d n = p.rel := by
  obtain ⟨B, ok⟩ := h
  refine ⟨B, ?_⟩
  intro n nB
  funext x y
  apply propext
  constructor
  · intro g
    have late := g n (Nat.le_refl _)
    by_cases xy : p x y
    · exact xy
    · obtain ⟨s, limit, arrived⟩ := ok (n, x)
      have step : d n x y = earliest fin p (hold x (n+1)) y + s y := arrived y
      rw [hold_earliest, ite_eq_right xy] at step
      have := limit y
      omega
  · intro xy i _
    have openFirst := necessary (ok (i, x)).possible xy
    change hold x (i+1) x ≤ d i x y at openFirst
    simp [hold] at openFirst
    exact openFirst

theorem unique_limit (hp : Uniform fin p (roundBook d)) (hq : Uniform fin q (roundBook d)) :
    p = q := by
  obtain ⟨a, ha⟩ := settles hp
  obtain ⟨b, hb⟩ := settles hq
  exact World.ext ((ha _ (Nat.le_max_left a b)).symm.trans (hb _ (Nat.le_max_right a b)))

/-- ある時から推理は永久に正しい。全記録と両立する法則は一つしかない。
    それでも、真の街に依存が一本でもあれば、有限の日記で候補は一つにならない。 -/
theorem right_without_knowing (hp : Uniform fin p (roundBook d)) (edge : p ≠ free E) :
    (∃ t, ∀ n ≥ t, Guess d n = p.rel) ∧
    Unique (fun q => Uniform fin q (roundBook d)) ∧
    ∀ t, ¬Unique (fun q => Through fin q d t) := by
  refine ⟨settles hp, fun _ _ h k => unique_limit h k, ?_⟩
  intro t unique
  have actual := restrict hp t
  have other : Through fin (free E) d t :=
    through_iff.mpr (free_replay fin (through_iff.mp actual))
  exact edge (unique p (free E) actual other)

/-- 推理が落ち着いた後、有限の日記と両立する街は、真の法則の部分順序
    （矢印をいくつか消しても推移律を満たすもの）ちょうど全部になる。 -/
theorem stable_candidates (hp : Uniform fin p (roundBook d)) :
    ∃ t, ∀ n ≥ t, ∀ q, Through fin q d n ↔ Inside q p := by
  obtain ⟨t, stable⟩ := settles hp
  refine ⟨t, fun n hn q => ⟨?_, ?_⟩⟩
  · intro hq x y xy
    have g := (guess_iff (restrict hp n) x y).mpr ⟨q, hq, xy⟩
    rw [stable n hn] at g
    exact g
  · intro qp
    exact through_iff.mpr (replay fin qp (through_iff.mp (restrict hp n)))

def SamePrefix {D : Type} (d e : Nat → D) (t : Nat) := ∀ k ≤ t, d k = e k

/-- 有限の説明には、同じ上限を守る無限の続きを必ず付けられる。 -/
theorem extend_prefix :
    Through fin q d t ↔ ∃ e, Uniform fin q (roundBook e) ∧ SamePrefix d e t := by
  constructor
  · rintro ⟨B, ok⟩
    let e : Diary E := fun k x =>
      if k ≤ t then d k x else earliest fin q (hold x (k+1))
    refine ⟨e, ⟨B, ?_⟩, fun k hk => by simp [e, hk]⟩
    rintro ⟨k, x⟩
    by_cases hk : k ≤ t
    · have h := ok (⟨k, Nat.lt_succ_of_le hk⟩, x)
      simpa [prefixBook, roundBook, e, hk] using h
    · apply Prompt.bounded
      intro y
      simp [roundBook, e, hk]
  · rintro ⟨e, ⟨B, ok⟩, same⟩
    refine ⟨B, ?_⟩
    rintro ⟨k, x⟩
    simpa [prefixBook, roundBook, same k.val (Nat.le_of_lt_succ k.isLt)] using ok (k.val, x)

/-- 別の街 q の無限の日記で、どんな長さまででもこの日記を真似できる条件。 -/
theorem approximable_iff (hp : Uniform fin p (roundBook d)) :
    (∀ t, ∃ e, Uniform fin q (roundBook e) ∧ SamePrefix d e t) ↔ Inside q p := by
  obtain ⟨t, stable⟩ := stable_candidates hp
  constructor
  · intro h
    exact (stable t (Nat.le_refl _) q).mp (extend_prefix.mpr (h t))
  · intro qp n
    exact extend_prefix.mp (through_iff.mpr (replay fin qp (through_iff.mp (restrict hp n))))

/-- 真の矢印 x → y を消して第 t 周の記録を説明するには、
    少なくとも t+1 区間の遅れを認め続けなければならない。 -/
theorem price_of_missing (hp : Uniform fin p (roundBook d)) {x y : E}
    (xy : p x y) (miss : ¬q x y) {B : Nat}
    (ok : Bounded fin B q (roundBook d (t, x))) : t+1 ≤ B := by
  obtain ⟨_, actual⟩ := hp
  have h := necessary (actual (t,x)).possible xy
  change hold x (t+1) x ≤ d t x y at h
  simp [hold] at h
  obtain ⟨slack, bound, arrives⟩ := ok
  have step : d t x y = earliest fin q (hold x (t+1)) y + slack y := arrives y
  rw [hold_earliest, ite_eq_right miss] at step
  have := bound y
  omega

end Observer.Post
