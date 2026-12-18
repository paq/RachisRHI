import Observer.Splice

/-!
# どこに読み取りの機会を足すか

局員に、自分で選んだ隙間に限って、任意の位置で机を読める機会を与える。
一つの隙間で何度読んでもよい。実際に一度読めば十分とは主張しない。
比較するのは、あり得る日記の全体である。
-/

namespace Observer.Shutter

open Classical
variable {E : Type} {o g : Photo E} {p q : World E} {G : Collection E}

/-- 追加の読み取りを許す隙間の集合 G。同じ夜に得た追加写真の組も照合する。 -/
def SameWith (o : Photo E) (G : Collection E) (p q : World E) :=
  ∀ r extra, (∀ d, extra d → G (gap o d)) →
    (Memory p o r extra ↔ Memory q o r extra)

private theorem extra_transfer (fin : Small E) (same : Same o p q)
    (agree : ∀ g, G g → SameAt o g p q) {r : Pages E} {extra : Collection E}
    (allowed : ∀ d, extra d → G (gap o d)) (mem : Memory p o r extra) : Memory q o r extra :=
  (memory_iff fin mem).mpr ⟨fun t ht => (same t ht _).mp (mem.matches.1 t ht),
    fun d hd => (agree _ (allowed d hd) d rfl).mp (mem.matches.2 d hd)⟩

private theorem read_one (fin : Small E) (both : SameWith o G p q)
    (hg : G g) {d : Photo E} (hd : gap o d = g) (cut : Cut p d) : Cut q d := by
  obtain ⟨w, pw, linear, pos⟩ := realize_cut fin cut
  let single := fun z => z = d
  have allowed : ∀ z, single z → G (gap o z) := by
    rintro z (rfl : z = d)
    rwa [hd]
  have h : Memory p o (past w) single :=
    ⟨w, pw, linear, fun t _ => before_clock w t, fun z eq => (show z = d from eq).symm ▸ pos⟩
  exact ((both _ single allowed).mp h).matches.2 d rfl

/-- 追加写真も一枚ずつで比較できる。複数の隙間にまたがる相関を取り落とさない。 -/
theorem extra_iff (fin : Small E) :
    SameWith o G p q ↔ Same o p q ∧ ∀ g, G g → SameAt o g p q := by
  constructor
  · intro both
    have symm : SameWith o G q p := fun r extra ok => (both r extra ok).symm
    exact ⟨(same_diaries fin).mpr (fun r => both r _ (fun _ no => no.elim)),
      fun _ hg _ hd => ⟨read_one fin both hg hd, read_one fin symm hg hd⟩⟩
  · rintro ⟨same, agree⟩ _ _ allowed
    exact ⟨extra_transfer fin same agree allowed, extra_transfer fin same.swap
      (fun _ h => (agree _ h).swap) allowed⟩

/-- 残っている候補のあいだで真偽が割れる矢印が、少なくとも一本ある隙間。 -/
def Critical (o : Photo E) (p : World E) (g : Photo E) : Prop :=
  ∃ x y, address o p y = g ∧ ceiling o p x y ∧ ¬core o p x y

theorem critical_iff :
    Critical o p g ↔ ∃ q, Same o p q ∧ ¬SameAt o g p q := by
  constructor
  · rintro ⟨x, y, pos, candidate, optional⟩
    by_cases xy : p x y
    · refine ⟨core o p, same_core, fun atG => optional ?_⟩
      exact ((same_at_iff (Same.self o p) same_core).mp atG y pos x).mp xy
    · obtain ⟨q, same, edge⟩ := admissible.mpr candidate
      refine ⟨q, same, fun atG => xy ?_⟩
      exact ((same_at_iff (Same.self o p) same).mp atG y pos x).mpr edge
  · rintro ⟨q, same, different⟩
    apply Classical.byContradiction
    intro no
    apply different
    apply (same_at_iff (Same.self o p) same).mpr
    intro y pos x
    have fixed : ceiling o p x y → core o p x y :=
      fun hi => Classical.byContradiction fun lo => no ⟨x, y, pos, hi, lo⟩
    exact ⟨fun xy => same.lower (fixed (under_ceiling xy)),
      fun xy => core_inside (fixed ((interval.mp same).2 xy))⟩

/-- その隙間だけで異なり、他の全ての隙間ではどの読み取りにも耐える街がある。 -/
theorem only_here (critical : Critical o p g) :
    ∃ q, Same o p q ∧ ¬SameAt o g p q ∧ ∀ h, h ≠ g → SameAt o h p q := by
  obtain ⟨w, same, diff⟩ := critical_iff.mp critical
  let choose := fun h => if h = g then w else p
  have each (h) : Same o p (choose h) := by
    unfold choose
    split
    · exact same
    · exact Same.self _ _
  obtain ⟨q, eq, atAll⟩ := independent_gaps each
  refine ⟨q, eq, fun here => diff (here.trans ?_), fun h nh => ?_⟩
  · simpa [choose] using atAll g
  · simpa [choose, nh] using (atAll h).swap

theorem all_columns (same : Same o p q) (atAll : ∀ g, SameAt o g p q) : p = q := by
  apply World.ext
  funext x y
  exact propext ((same_at_iff (Same.self o p) same).mp (atAll _) y rfl x)

/-- 完全復元に必要十分な読み取り位置。重要な隙間を一つでも外せば、
    他を全部読んでも区別できない世界がある。 -/
theorem exact_gaps (fin : Small E) :
    (∀ q, SameWith o G p q → p = q) ↔ ∀ g, Critical o p g → G g := by
  constructor
  · intro unique g needed
    apply Classical.byContradiction
    intro no
    obtain ⟨q, eq, different, rest⟩ := only_here needed
    have same : SameWith o G p q :=
      (extra_iff fin).mpr ⟨eq, fun h yes => rest h (fun e => no (e ▸ yes))⟩
    have equal := unique q same
    subst q
    exact different (fun _ _ => Iff.rfl)
  · intro all q matchAll
    obtain ⟨eq, atG⟩ := (extra_iff fin).mp matchAll
    apply all_columns eq
    intro g
    apply Classical.byContradiction
    intro different
    exact different (atG g (all g (critical_iff.mpr ⟨q, eq, different⟩)))

end Observer.Shutter
