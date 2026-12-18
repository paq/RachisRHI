import Std

/-!
# 時刻をなくした街

各窓は一度だけ明暗を反転する。最初の明かりも撮影時刻も分からない。
許された途中状態をすべて写したアルバムから、何が復元できるだろうか。

同じディレクトリの Album.html で五軒の街を試せる。証明の検査は lean Album.lean で行う。

窓の集合を I とし、写真を I → Prop とする。点灯が真、消灯が偽。
因果関係 r i j は「j が反転したなら i は反転済み」を意味する。
-/

namespace Album

abbrev Photo (I : Type) := I → Prop
abbrev Book (I : Type) := Photo I → Prop
variable {I : Type} {A : Book I} {s t p : Photo I} {r : I → I → Prop}

def negative (x : Photo I) : Photo I := fun i => ¬x i
def change (s x : Photo I) : Photo I := fun i => ¬(s i ↔ x i)

def vote (x y z : Photo I) : Photo I :=
  fun i => (x i ∧ y i) ∨ (y i ∧ z i) ∨ (z i ∧ x i)

def Majority (A : Book I) : Prop :=
  ∀ x y z, A x → A y → A z → A (vote x y z)

/-- 二つの窓が、どの写真を比べても一緒にしか変わらないなら、同じ窓である。 -/
def Separate (A : Book I) : Prop :=
  ∀ i j, (∀ x y, A x → A y → (change x y i ↔ change x y j)) → i = j

def Past (r : I → I → Prop) (d : Photo I) : Prop :=
  ∀ i j, r i j → d j → d i

structure Generates (A : Book I) (s : Photo I) (r : I → I → Prop) : Prop where
  refl : ∀ i, r i i
  antisymm : ∀ i j, r i j → r j i → i = j
  trans : ∀ i j k, r i j → r j k → r i k
  photos : ∀ p, A p ↔ Past r (change s p)

/-- 最初の写真を一枚選んで、二つの窓ごとに反転の含意を読む。 -/
def before (A : Book I) (s : Photo I) (i j : I) : Prop :=
  ∀ p, A p → change s p j → change s p i

theorem change_twice (s p : Photo I) : change s (change s p) = p := by
  funext i
  apply propext
  unfold change
  grind

theorem Generates.ends (g : Generates A s r) : A s ∧ A (negative s) := by
  simp [g.photos, Past, change, negative]

/-- 本当にこの街から得られた写真なら、始点を一枚知れば順序が一意に復元できる。 -/
theorem Generates.recover (g : Generates A s r) (i j : I) : before A s i j ↔ r i j := by
  constructor
  · intro h
    let past := fun k => r k j
    have hp : A (change s past) := by
      rw [g.photos, change_twice]
      exact fun a b hab hbj => g.trans a b j hab hbj
    have test := h _ hp
    rw [change_twice] at test
    exact test (g.refl j)
  · exact fun hij x hx => (g.photos x).mp hx i j hij

theorem Generates.separate (g : Generates A s r) : Separate A := by
  intro i j h
  apply g.antisymm
  · exact (g.recover i j).mp (fun x hx => (h s x g.ends.1 hx).mpr)
  · exact (g.recover j i).mp (fun x hx => (h s x g.ends.1 hx).mp)

theorem Generates.majority (g : Generates A s r) : Majority A := by
  intro x y z hx hy hz
  apply (g.photos _).mpr
  intro i j hij
  have h₁ := (g.photos x).mp hx i j hij
  have h₂ := (g.photos y).mp hy i j hij
  have h₃ := (g.photos z).mp hz i j hij
  unfold change vote at *
  grind

/-!
## 二つの窓から一枚の写真へ

欲しい写真 p がある。窓をどの二つに限っても p と一致する一枚が見つかるとする。
窓のリストが i, j, 残り と並んでいたら、次の三枚を作る。

* i と残りが正しい写真
* j と残りが正しい写真
* i と j が正しい写真

どの窓も少なくとも二票を得る。これが帰納法の一段になる。
-/

def Pairs (A : Book I) (p : Photo I) : Prop :=
  ∀ i j, ∃ x, A x ∧ (x i ↔ p i) ∧ (x j ↔ p j)

theorem patch (maj : Majority A) (nonempty : ∃ x, A x) (pairs : Pairs A p) (xs : List I) :
    ∃ x, A x ∧ ∀ i ∈ xs, x i ↔ p i := by
  match xs with
  | [] =>
    obtain ⟨x, hx⟩ := nonempty
    exact ⟨x, hx, by simp⟩
  | [i] =>
    obtain ⟨x, hx, hi, _⟩ := pairs i i
    exact ⟨x, hx, by simpa using hi⟩
  | i :: j :: rest =>
    obtain ⟨x, hx, ax⟩ := patch maj nonempty pairs (i :: rest)
    obtain ⟨y, hy, ay⟩ := patch maj nonempty pairs (j :: rest)
    obtain ⟨z, hz, zi, zj⟩ := pairs i j
    refine ⟨vote x y z, maj _ _ _ hx hy hz, ?_⟩
    intro k hk
    simp only [List.mem_cons] at hk
    rcases hk with rfl | rfl | hk
    · have := ax k List.mem_cons_self
      unfold vote
      grind
    · have := ay k List.mem_cons_self
      unfold vote
      grind
    · have h₁ := ax k (List.mem_cons.mpr (.inr hk))
      have h₂ := ay k (List.mem_cons.mpr (.inr hk))
      unfold vote
      grind
termination_by xs.length

/-- 一方だけが変わっている二窓を写す写真がないとしたら、
    その二窓には反対の含意があり、p が過去であることに反する。 -/
private theorem mixed (hp : Past (before A s) (change s p)) {i j : I}
    (hi : ¬change s p i) (hj : change s p j) :
    ∃ x, A x ∧ (x i ↔ p i) ∧ (x j ↔ p j) := by
  have gap : ¬ before A s i j := fun h => hi (hp i j h hj)
  simp only [before, Classical.not_forall] at gap
  obtain ⟨x, hx, xj, xi⟩ := gap
  refine ⟨x, hx, ?_⟩
  unfold change at hi hj xj xi
  grind

theorem past_pairs (ends : A s ∧ A (negative s)) (hp : Past (before A s) (change s p)) :
    Pairs A p := by
  intro i j
  by_cases hi : change s p i <;> by_cases hj : change s p j
  · refine ⟨negative s, ends.2, ?_⟩
    unfold change at hi hj
    unfold negative
    grind
  · obtain ⟨x, hx, xj, xi⟩ := mixed hp hj hi
    exact ⟨x, hx, xi, xj⟩
  · exact mixed hp hi hj
  · refine ⟨s, ends.1, ?_⟩
    unfold change at hi hj
    grind

theorem rebase (s x y : Photo I) (i : I) :
    change x y i ↔ ¬(change s x i ↔ change s y i) := by
  unfold change
  grind

/-- どんな有限個の窓に絞っても、その部分が本物の一枚と一致する。 -/
def Local (A : Book I) (p : Photo I) : Prop :=
  ∀ xs : List I, ∃ x, A x ∧ ∀ i ∈ xs, x i ↔ p i

/-- 積位相での閉性。有限の街では自動的に成立する。 -/
def Closed (A : Book I) : Prop := ∀ p, Local A p → A p

/-- アルバムから読める順序が予言するのは、有限の観測で否定できない写真の全体。 -/
theorem local_iff_past (ends : A s ∧ A (negative s)) (maj : Majority A) :
    Local A p ↔ Past (before A s) (change s p) := by
  refine ⟨?_, fun hp => patch maj ⟨s, ends.1⟩ (past_pairs ends hp)⟩
  intro localMatch
  intro i j hij
  obtain ⟨x, hx, eq⟩ := localMatch [i, j]
  have step := hij x hx
  unfold change at step
  rw [eq i (by simp), eq j (by simp)] at step
  exact step

theorem Generates.closed (g : Generates A s r) : Closed A := by
  intro p localMatch
  have hp := (local_iff_past g.ends g.majority).mp localMatch
  exact (g.photos p).mpr (fun i j hij => hp i j ((g.recover i j).mpr hij))

/-- 無限の街も含めた復元定理。窓の数に関する仮定はない。 -/
theorem classification :
    (∃ r, Generates A s r) ↔ A s ∧ A (negative s) ∧ Separate A ∧ Majority A ∧ Closed A := by
  constructor
  · rintro ⟨r, g⟩
    exact ⟨g.ends.1, g.ends.2, g.separate, g.majority, g.closed⟩
  · rintro ⟨start, finish, sep, maj, closed⟩
    refine ⟨before A s, ⟨fun _ _ _ h => h, ?_, ?_, ?_⟩⟩
    · intro i j hij hji
      apply sep
      intro x y hx hy
      have eq (p : Photo I) (hp : A p) : change s p i ↔ change s p j :=
        ⟨hji p hp, hij p hp⟩
      rw [rebase s x y i, rebase s x y j, eq x hx, eq y hy]
    · exact fun _ _ _ hij hjk x hx hk => hij x hx (hjk x hx hk)
    · intro x
      constructor
      · exact fun hx _ _ h => h x hx
      · exact fun hp => closed x ((local_iff_past ⟨start, finish⟩ maj).mpr hp)

/-- 有限の街で、指定した一枚を始点に選べるかを写真だけで判定する。 -/
theorem recognition (finite : ∃ xs : List I, ∀ i, i ∈ xs) :
    (∃ r, Generates A s r) ↔ A s ∧ A (negative s) ∧ Separate A ∧ Majority A := by
  have closed : Closed A := by
    intro p localMatch
    obtain ⟨xs, hall⟩ := finite
    obtain ⟨x, hx, eq⟩ := localMatch xs
    have same : x = p := funext (fun i => propext (eq i (hall i)))
    exact same ▸ hx
  simp [classification, closed]

/-- 二枚を始点に選べるのは、因果関係でつながった窓をひとまとまりに反転したとき。 -/
theorem Generates.origins (g : Generates A s r) :
    (A t ∧ A (negative t)) ↔ ∀ i j, r i j → (change s t i ↔ change s t j) := by
  rw [g.photos, g.photos]
  constructor
  · rintro ⟨ht, hn⟩ i j h
    have f := ht i j h
    have b := hn i j h
    unfold change negative at b
    unfold change at f ⊢
    grind
  · intro h
    refine ⟨fun i j hij => (h i j hij).mpr, ?_⟩
    intro i j hij
    have eq := h i j hij
    unfold change negative
    unfold change at eq
    grind

/-- 一つの岸だけを反転すると、その岸の内部だけ因果の向きが逆になる。 -/
theorem Generates.reverse (g : Generates A s r) (ends : A t ∧ A (negative t)) (i j : I) :
    before A t i j ↔ (¬change s t i ∧ r i j) ∨ (change s t i ∧ r j i) := by
  have align := g.origins.mp ends
  have test (x : Photo I) (k : I) := rebase s t x k
  constructor
  · intro b
    have same : change s t i ↔ change s t j := by
      have h₁ := b s g.ends.1
      have h₂ := b (negative s) g.ends.2
      unfold change negative at h₂
      unfold change at h₁ ⊢
      grind
    by_cases hi : change s t i
    · right
      refine ⟨hi, (g.recover j i).mp ?_⟩
      intro x hx
      have h := b x hx
      rw [test x i, test x j] at h
      grind
    · left
      refine ⟨hi, (g.recover i j).mp ?_⟩
      intro x hx
      have h := b x hx
      rw [test x i, test x j] at h
      grind
  · intro h x hx
    rw [test x i, test x j]
    rcases h with ⟨hi, hij⟩ | ⟨hi, hji⟩
    · have same := align i j hij
      have step := (g.photos x).mp hx i j hij
      grind
    · have same := align j i hji
      have step := (g.photos x).mp hx j i hji
      grind

/-!
## 川を挟んだ五軒の家

下位ビットから順に A, B, C, D, E。最初は A, C, E が点灯している。
左岸は B の後に A と C、右岸は D の後に E が変わる。
照明の状態を表す五ビットを 0 から 31 まで走査して、図の数字を検算する。
-/

namespace River

def photos : List Nat := (List.range 32).filter fun p =>
  let d := p ^^^ 21
  (!(d.testBit 0 || d.testBit 2) || d.testBit 1) && (!d.testBit 4 || d.testBit 3)

#guard photos.length == 15
#guard photos.filter (fun p => photos.contains (31 ^^^ p)) == [10, 13, 18, 21]

def remaining := photos.erase 31

-- 全灯の写真を抜いても、任意の二窓に限れば全灯の像が残っている。
#guard (List.range 5).all fun i => (List.range 5).all fun j =>
  remaining.any fun p => p.testBit i && p.testBit j

def triples : List (Nat × Nat × Nat) :=
  remaining.flatMap fun x => remaining.flatMap fun y => remaining.filterMap fun z =>
    if x < y ∧ y < z then some (x, y, z) else none

#guard triples.length == 364
#guard (triples.countP fun (x, y, z) => (x &&& y ||| y &&& z ||| z &&& x) == 31) == 41

end River

/-!
## 果てのない通り

窓に 0, 1, 2, … と番号を付ける。ある場所から先はすべて点灯、あるいは
すべて消灯している写真だけを残す。どこから先かは写真ごとに違ってよい。

一つおきに灯りがどこまでも続く夜を想像する。どれだけ遠くまで見に行っても、
そこまでの写り方は本物の一枚と一致する。それでもその夜はここにはない。
-/

namespace Street

def horizon : Book Nat := fun x => ∃ n, ∀ k, n ≤ k → (x k ↔ x n)
def alternating : Photo Nat := fun i => i % 2 = 0

theorem any_fragment (p : Photo Nat) : Local horizon p := by
  intro xs
  let m := (0 :: xs).max (by simp)
  let x := fun i => i ≤ m ∧ p i
  refine ⟨x, ⟨m+1, ?_⟩, ?_⟩
  · intro k hk
    have hn : ¬k ≤ m := by omega
    simp [x, hn, Nat.not_succ_le_self]
  · intro i hi
    have bound : i ≤ m := List.le_max_of_mem (List.mem_cons.mpr (.inr hi))
    simp [x, bound]

theorem missing : ¬horizon alternating := by
  rintro ⟨n, h⟩
  have step := h (n+1) (by omega)
  unfold alternating at step
  omega

theorem no_world : ¬∃ s r, Generates horizon s r := by
  rintro ⟨s, r, g⟩
  exact missing (g.closed alternating (any_fragment alternating))

/-- 陰画、窓の区別、多数決。有限の街で必要な検査はすべて通る。 -/
theorem passes_finite_tests :
    horizon (fun _ => False) ∧ horizon (fun _ => True) ∧ Separate horizon ∧ Majority horizon := by
  refine ⟨⟨0, fun _ _ => Iff.rfl⟩, ⟨0, fun _ _ => Iff.rfl⟩, ?_, ?_⟩
  · intro i j agree
    obtain ⟨x, hx, eq⟩ := any_fragment (fun k => i = k) [i, j]
    have h := agree (fun _ => False) x ⟨0, fun _ _ => Iff.rfl⟩ hx
    simpa [change, eq i (by simp), eq j (by simp)] using h
  · rintro x y z ⟨a, ha⟩ ⟨b, hb⟩ ⟨c, hc⟩
    let n := max a (max b c)
    refine ⟨n, ?_⟩
    intro k hk
    unfold vote
    rw [ha k (by omega), hb k (by omega), hc k (by omega),
        ha n (by omega), hb n (by omega), hc n (by omega)]

end Street

end Album
