import Observer.Game

/-!
# 最後の鍵

窓が二つ以上あるとき、どんな開け方でも最悪 n 晩かかる。
夜の途中で届いた手紙を見て開け方を変えても、この下限は変わらない。

反例を選ぶ側は、残った窓の一つを他の全員の必要条件にする。
どの窓を選べばよいかは、局員の行動も街の法則で変わるため自明でない。
-/

namespace Observer.Post

open Classical

variable {E : Type} {fin : Small E} {B : Nat} {H : Hypotheses E}
  {π : Rule E} {xs : List E} {p q base : World E} {a b : Page E}

/-- xs の外から出る矢印は base で固定し、内側には好きな順序 u を埋め込む。
    内側から外側へは依存を作らない。 -/
private structure Block (xs : List E) (base u p : World E) : Prop where
  outside : ∀ x, x ∉ xs → ∀ y, p x y ↔ base x y
  inside : ∀ x, x ∈ xs → ∀ y, p x y ↔ y ∈ xs ∧ u x y

private def Room (H : Hypotheses E) (xs : List E) : Prop :=
  ∃ base, ∀ u, ∃ p, H p ∧ Block xs base u p

private theorem Block.fixed_inputs {u v : World E}
    (bp : Block xs base u p) (bq : Block xs base v q) {x : E} (hx : x ∉ xs) (y : E) :
    p y x ↔ q y x := by
  by_cases hy : y ∈ xs
  · simp [bp.inside y hy, bq.inside y hy, hx]
  · rw [bp.outside y hy, bq.outside y hy]

/-- まだ考えている窓のうち x を全員の必要条件にし、それ以外の関係を u に従わせる。 -/
private def root (x : E) (u : World E) : World E where
  rel i j := i = x ∨ j ≠ x ∧ u i j
  refl i := by
    by_cases e : i = x
    · exact .inl e
    · exact .inr ⟨e, u.refl i⟩
  trans := by
    rintro i j k (e | ⟨ne, ij⟩) jk
    · exact .inl e
    · rcases jk with h | ⟨nk, h⟩
      · exact (ne h).elim
      · exact .inr ⟨nk, u.trans ij h⟩
  anti := by
    rintro i j (ei | ⟨nj, ij⟩) (ej | ⟨ni, ji⟩)
    · exact ei.trans ej.symm
    · exact (ni ei).elim
    · exact (nj ej).elim
    · exact u.anti ij ji

private theorem Block.waits {x : E} {u : World E} (h : Block xs base (root x u) p)
    (hx : x ∈ xs) (fast : Prompt fin p a) {y : E} (hy : y ∈ xs) :
    a.key x ≤ a.arrival y := by
  rw [fast]
  exact earliest_ge _ _ _ ((h.inside x hx y).mpr ⟨hy, .inl rfl⟩)

/-- 分岐ごとに x 自身の開く時刻を比べる。遅い方の街で、早い方の
    根 y は全く同じ時刻に開く。それまで両方の街で内側からの手紙は来ない。 -/
private theorem compare_roots {x y : E}
    (hx : x ∈ xs) (hy : y ∈ xs)
    (bp : Block xs base (root x (free E)) p) (bq : Block xs base (root y (free E)) q)
    (ha : π.allows a) (hb : π.allows b)
    (fa : Prompt fin p a) (fb : Prompt fin q b)
    (later : b.key y ≤ a.key x) : a.key y ≤ a.key x := by
  have same : SameBefore a b (b.key y) := by
    apply same_history (s := fun _ => 0) ha hb fa fb
    intro z early
    apply bp.fixed_inputs bq
    intro hz
    have f := bp.waits hx fa hz
    have g := bq.waits hy fb hz
    omega
  rw [← π.causal hb ha _ same.swap y (Nat.le_refl _)]
  exact later

/-- 根を一つ決めた後も残りの全順序・半順序が自由に選べる。 -/
private theorem Block.shrink {x : E} {u : World E} (nd : xs.Nodup)
    (bp : Block xs base (root x (free E)) p) (bq : Block xs base (root x u) q) :
    Block (xs.erase x) p u q := by
  constructor
  · intro i hi j
    by_cases hm : i ∈ xs
    · have eq : i = x := Classical.byContradiction fun ne =>
        hi (nd.mem_erase_iff.mpr ⟨ne, hm⟩)
      rw [bp.inside i hm, bq.inside i hm]
      simp [root, eq]
    · rw [bp.outside i hm, bq.outside i hm]
  · intro i hi j
    obtain ⟨ne, hm⟩ := nd.mem_erase_iff.mp hi
    rw [bq.inside i hm, nd.mem_erase_iff]
    simp [root, ne, and_assoc, and_left_comm]

/-- p の原因を増やしても、追加分の開錠が全て元の到着以内なら、最速の記録は同じ。 -/
private theorem keep_page (fast : Prompt fin p a) (pq : Inside p q)
    (ok : Fits q a.key a.arrival) : Prompt fin q a := by
  intro y
  apply Nat.le_antisymm
  · rw [fast y]
    exact earliest_ge fin q a.key (pq (last_cause fin p a.key y))
  · exact ok (last_cause fin q a.key y)

/-- x が最後に開けば、残りの窓どうしにどんな順序を入れても開錠と到着の全記録が保たれる。 -/
private theorem keep_root_page {x : E} {u : World E} (hx : x ∈ xs)
    (bp : Block xs base (root x (free E)) p) (bq : Block xs base (root x u) q)
    (fast : Prompt fin p a) (last : ∀ i ∈ xs, a.key i ≤ a.key x) : Prompt fin q a := by
  apply keep_page fast
  · intro i j ij
    by_cases h : i ∈ xs
    · obtain ⟨hj, e | ⟨nj, eq⟩⟩ := (bp.inside i h j).mp ij
      · exact (bq.inside i h j).mpr ⟨hj, .inl e⟩
      · exact (show i = j from eq) ▸ q.refl i
    · exact (bq.outside i h j).mpr ((bp.outside i h j).mp ij)
  · intro i j ij
    by_cases h : i ∈ xs
    · exact Nat.le_trans (last i h) (bp.waits hx fast ((bq.inside i h j).mp ij).1)
    · have same := (bp.outside i h j).mpr ((bq.outside i h j).mp ij)
      rw [fast j]
      exact earliest_ge _ _ _ same

/-- 一晩で、少なくとも一つの分岐では xs の大きさが一つしか減らない。 -/
private theorem peel (room : Room H xs) (nd : xs.Nodup) (nonempty : xs ≠ [])
    (live : Live fin B H π) :
    ∃ x ∈ xs, ∃ a, π.allows a ∧ Room (After fin B H a) (xs.erase x) := by
  obtain ⟨base, worlds⟩ := room
  have branches (x : E) : ∃ a, π.allows a ∧
      ∃ p, Block xs base (root x (free E)) p ∧ Prompt fin p a := by
    obtain ⟨p, hp, shape⟩ := worlds (root x (free E))
    obtain ⟨a, ha, fast⟩ := live.prompt hp
    exact ⟨a, ha, p, shape, fast⟩
  obtain ⟨book, branch⟩ := Classical.axiomOfChoice branches
  let time := fun x => (book x).key x
  let x := xs.maxOn time nonempty
  have hx : x ∈ xs := List.maxOn_mem
  obtain ⟨ok, p, bp, fast⟩ := branch x
  have last : ∀ y ∈ xs, (book x).key y ≤ (book x).key x := by
    intro y hy
    obtain ⟨ok', q, bq, fast'⟩ := branch y
    exact compare_roots hx hy bp bq ok ok' fast fast' (List.le_apply_maxOn_of_mem (f := time) hy)
  refine ⟨x, hx, book x, ok, p, ?_⟩
  intro u
  obtain ⟨q, hq, bq⟩ := worlds (root x u)
  exact ⟨q, ⟨hq, (keep_root_page hx bp bq fast last).bounded B⟩, bp.shrink nd bq⟩

private theorem two_names (nd : xs.Nodup) (size : 2 ≤ xs.length) :
    ∃ x ∈ xs, ∃ y ∈ xs, x ≠ y := by
  match xs with
  | [] | [_] => simp at size
  | x :: y :: tail =>
    have h := (List.nodup_cons.mp nd).1
    exact ⟨x, List.mem_cons_self, y, by simp, fun e => h (by simp [e])⟩

/-- 最後に二つ残ったときは別の戦略をとる。独立な街を走らせてから、
    先に開いた方から遅い方へ矢印を一本足す。 -/
private theorem one_more_world
    (worlds : ∀ u, ∃ q, H q ∧ Block xs base u q)
    (hp : Block xs base (free E) p) (fast : Prompt fin p a)
    {x y : E} (hx : x ∈ xs) (hy : y ∈ xs) (ne : x ≠ y) (le : a.key x ≤ a.key y) :
    ∃ q, H q ∧ Prompt fin q a ∧ q ≠ p := by
  have notBack : ¬free E y x := fun e => ne (Eq.symm e)
  obtain ⟨q, hq, bq⟩ := worlds ((free E).link x y notBack)
  refine ⟨q, hq, keep_page fast ?_ ?_, ?_⟩
  · intro i j ij
    by_cases h : i ∈ xs
    · have eq : i = j := ((hp.inside i h j).mp ij).2
      exact eq ▸ q.refl i
    · exact (bq.outside i h j).mpr ((hp.outside i h j).mp ij)
  · intro i j ij
    rw [fast j]
    by_cases h : i ∈ xs
    · have e : i = j ∨ i = x ∧ y = j := ((bq.inside i h j).mp ij).2
      rcases e with rfl | ⟨rfl, rfl⟩
      · exact earliest_ge fin p _ (p.refl i)
      · exact Nat.le_trans le (earliest_ge fin p _ (p.refl y))
    · exact earliest_ge fin p _ ((hp.outside i h j).mpr ((bq.outside i h j).mp ij))
  · intro eq
    have xy := (bq.inside x hx y).mpr ⟨hy, .inr ⟨rfl, rfl⟩⟩
    rw [eq] at xy
    exact ne ((hp.inside x hx y).mp xy).2

private theorem last_pair (room : Room H xs) (nd : xs.Nodup) (size : 2 ≤ xs.length)
    (live : Live fin B H π) :
    ∃ a, π.allows a ∧ ¬Unique (After fin B H a) := by
  obtain ⟨base, worlds⟩ := room
  obtain ⟨p, ok, hp⟩ := worlds (free E)
  obtain ⟨a, used, fast⟩ := live.prompt ok
  obtain ⟨x, hx, y, hy, ne⟩ := two_names nd size
  have other : ∃ q, H q ∧ Prompt fin q a ∧ q ≠ p := by
    rcases Nat.le_total (a.key x) (a.key y) with le | le
    · exact one_more_world worlds hp fast hx hy ne le
    · exact one_more_world worlds hp fast hy hx (Ne.symm ne) le
  obtain ⟨q, ok', fast', diff⟩ := other
  exact ⟨a, used, fun only => diff (only q p ⟨ok', fast'.bounded B⟩ ⟨ok, fast.bounded B⟩)⟩

private theorem nights_needed {n : Nat} (room : Room H xs)
    (nd : xs.Nodup) (size : 2 ≤ xs.length) (learn : Learns fin B n H) : xs.length ≤ n := by
  induction n generalizing H xs with
  | zero =>
    obtain ⟨a, _, notUnique⟩ := last_pair room nd size (fixed_live fin B H (fun _ => 0))
    exact (notUnique (fun p q hp hq => learn p q hp.1 hq.1)).elim
  | succ n ih =>
    obtain ⟨π, live, later⟩ := learn
    by_cases two : xs.length = 2
    · obtain ⟨a, used, amb⟩ := last_pair room nd size live
      have nz : n ≠ 0 := by
        rintro rfl
        exact amb (later a used)
      omega
    · obtain ⟨x, hx, a, ok, remaining⟩ :=
        peel room nd (List.ne_nil_of_length_pos (by omega)) live
      have len := List.length_erase_of_mem hx
      have bound := ih remaining (nd.erase x) (by omega) (later a ok)
      omega

/-- n ≥ 2 の窓に対する最悪時の必要十分な晩数。上限は固定手順、
    下限は晩の途中でも届いた手紙に反応できる全ての手順に対するもの。 -/
theorem exact_nights (fin : Small E) (B : Nat) (xs : List E)
    (all : ∀ x, x ∈ xs) (nd : xs.Nodup) (size : 2 ≤ xs.length) :
    Learns fin B xs.length (fun _ => True) ∧
      ∀ n, Learns fin B n (fun _ => True) → xs.length ≤ n := by
  have start : Room (fun _ => True) xs := by
    refine ⟨free E, fun u => ⟨u, trivial, ⟨?_, ?_⟩⟩⟩
    · exact fun x h => (h (all x)).elim
    · exact fun _ _ y => by simp [all y]
  exact ⟨upper fin B xs all, fun _ learn => nights_needed start nd size learn⟩

end Observer.Post
