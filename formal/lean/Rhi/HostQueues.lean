import Rhi.Retirement

/-!
# 解放条件を変えずに読まなければならないキュー

対象の点のうち、GPU 上で極大なものが載るキューが要る。
それに加えて、対象の点までに一つでも回収条件があるキューも要る。
ここでの対象は、呼び出し側が確認すべき全ての利用を集めたリスト。
-/

namespace Rhi

variable {P : Type}

theorem Trace.Generated.antisymm {t : Trace P} (ht : t.Generated) {x y : P}
    (xy : t.before x y) (yx : t.before y x) : x = y := by
  induction ht with
  | empty => cases x
  | submit _ _ _ ih =>
    cases x <;> cases y
    · rfl
    · contradiction
    · contradiction
    · exact congrArg some (ih xy yx)

theorem Trace.Generated.positive {t : Trace P} (ht : t.Generated) (x : P) : 0 < t.value x := by
  induction ht with
  | empty => cases x
  | submit _ _ _ ih =>
    cases x with
    | none => exact Nat.zero_lt_succ _
    | some x => exact ih x

/-- 空の Trace からの提出では 1 から始まる連続した値を使う。 -/
theorem Trace.Generated.dense {t : Trace P} (ht : t.Generated) {x : P} {v : Nat}
    (pos : 0 < v) (le : v ≤ t.value x) : ∃ y, t.queue y = t.queue x ∧ t.value y = v := by
  induction ht with
  | empty => cases x
  | @submit P t _ q waits ih =>
    cases x with
    | some x =>
      obtain ⟨y, same, eq⟩ := ih (x := x) le
      exact ⟨some y, same, eq⟩
    | none =>
      change v ≤ t.nextValue q at le
      rcases Nat.eq_or_lt_of_le le with eq | lt
      · exact ⟨none, rfl, eq.symm⟩
      let values := (t.points.filter fun p => t.queue p == q).map t.value
      have mem : (0 :: values).max (by simp) ∈ 0 :: values := List.max_mem (by simp)
      have bound : v ≤ (0 :: values).max (by simp) := Nat.le_of_lt_succ lt
      rcases List.mem_cons.mp mem with zero | rest
      · omega
      obtain ⟨z, hz, val⟩ := List.mem_map.mp rest
      obtain ⟨y, same, eq⟩ := ih (x := z) (val.symm ▸ bound)
      exact ⟨some y, same.trans (eq_of_beq (List.mem_filter.mp hz).2), eq⟩

namespace Retirement

variable (m : Retirement P)

/-- リスト内に、自分より真に後の点がない。重複した点は無視する。 -/
def maximal (xs : List P) (x : P) : Bool :=
  xs.all fun y => !m.trace.before x y || m.trace.before y x

theorem maximal_iff (ht : m.trace.Generated) {xs : List P} {x : P} :
    m.maximal xs x ↔ ∀ y ∈ xs, m.trace.before x y → y = x := by
  rw [maximal, List.all_eq_true]
  constructor
  · intro all y hy xy
    have yx := all y hy
    simp [xy] at yx
    exact ht.antisymm yx xy
  · intro h y hy
    cases xy : m.trace.before x y
    · rfl
    · have eq := h y hy xy
      subst y
      simp [xy]

/-- 他の対象に先行する点の信号は、極大な対象から常に復元できる。 -/
theorem above (ht : m.trace.Generated) {x : P} {xs : List P}
    (found : ∃ y ∈ xs, m.trace.before x y) :
    ∃ y ∈ xs, m.trace.before x y ∧ m.maximal xs y := by
  induction xs with
  | nil => simp at found
  | cons z zs ih =>
    by_cases tail : ∃ y ∈ zs, m.trace.before x y
    · obtain ⟨y, hy, xy, top⟩ := ih tail
      have last := (m.maximal_iff ht).mp top
      by_cases yz : m.trace.before y z
      · refine ⟨z, by simp, m.trace.trans xy yz, (m.maximal_iff ht).mpr ?_⟩
        intro w hw zw
        rcases List.mem_cons.mp hw with eq | h
        · exact eq
        · have wy := last w h (m.trace.trans yz zw)
          exact ht.antisymm (wy.symm ▸ yz) zw
      · refine ⟨y, by simp [hy], xy, (m.maximal_iff ht).mpr ?_⟩
        intro w hw yw
        rcases List.mem_cons.mp hw with rfl | h
        · contradiction
        · exact last w h yw
    · obtain ⟨y, hy, xy⟩ := found
      rcases List.mem_cons.mp hy with eq | h
      · subst y
        refine ⟨z, by simp, xy, (m.maximal_iff ht).mpr ?_⟩
        intro w hw zw
        exact (List.mem_cons.mp hw).resolve_right (fun h => tail ⟨w, h, m.trace.trans xy zw⟩)
      · exact (tail ⟨y,h,xy⟩).elim

/-- 極大な利用点と、利用点までの回収用フェンスのある点を集める。
    元のリストにない、少し前の点を選ぶこともある。 -/
def basis (xs : List P) : List P :=
  xs.filter (m.maximal xs) ++ m.trace.points.filter fun g => xs.any (m.guard g)

theorem basis_iff {xs : List P} {x : P} :
    x ∈ m.basis xs ↔ (x ∈ xs ∧ m.maximal xs x) ∨ ∃ y ∈ xs, m.guard x y := by
  simp [basis, m.trace.issued]

def queues (xs : List P) : List Queue :=
  [.graphics, .compute, .copy].filter fun q =>
    (m.basis xs).any fun x => m.trace.queue x == q

theorem queues_iff {xs : List P} {q : Queue} :
    q ∈ m.queues xs ↔ ∃ x ∈ m.basis xs, m.trace.queue x = q := by
  have listed : q ∈ [Queue.graphics, .compute, .copy] := by cases q <;> decide
  simp [queues, listed]

theorem distinct (xs : List P) : (m.queues xs).Nodup :=
  (show [Queue.graphics, .compute, .copy].Nodup by decide).sublist List.filter_sublist

/-- 極大点で信号を、フェンスのある点で追加条件を確認すればちょうど足りる。 -/
theorem sufficient (ht : m.trace.Generated) {s : State P} (ok : m.Possible s) (xs : List P) :
    m.All s xs ↔ m.All s (m.basis xs) := by
  constructor
  · intro all x hx
    rcases m.basis_iff.mp hx with ⟨here, _⟩ | ⟨y, hy, guard⟩
    · exact all x here
    · obtain ⟨_, eq, le⟩ := m.guard_iff.mp guard
      exact m.fifo ok eq le (all y hy)
  · intro checked x hx
    constructor
    · obtain ⟨y, hy, xy, top⟩ :=
        m.above ht (xs := xs) (x := x) ⟨x, hx, m.trace.timeline rfl (Nat.le_refl _)⟩
      exact ok.1.closed _ _ xy (checked y (m.basis_iff.mpr (.inl ⟨hy, top⟩))).1
    · intro g hg
      have seen := checked g (m.basis_iff.mpr (.inr ⟨x, hx, hg⟩))
      exact seen.2 g (m.guard_iff.mpr ⟨(m.guard_iff.mp hg).1, rfl, Nat.le_refl _⟩)

/-!
## 必要性

同じ一つの成功状態 least xs を固定する。選ばれた点のどれについても、
他のキューと同じキューの手前の点の結果を変えずに、失敗する状態を作れる。
全ての反例を一つの成功状態に対して作れることが、適応的な照会の下限に効く。
-/

def AgreeBelow (x : P) (s u : State P) :=
  ∀ y, (m.trace.queue y = m.trace.queue x → m.trace.value y < m.trace.value x) →
    (m.Complete s y ↔ m.Complete u y)

private def hide (s : State P) (x : P) (dropSignal : Prop) : State P where
  signal y := s.signal y ∧ (dropSignal → y ≠ x)
  cleared g := s.cleared g ∧ g ≠ x

private theorem unchanged (s : State P) (x : P) (dropSignal : Prop) :
    m.AgreeBelow x s (hide s x dropSignal) := by
  intro y earlier
  have ne : y ≠ x := by
    rintro rfl
    exact Nat.lt_irrefl _ (earlier rfl)
  constructor
  · rintro ⟨sig, cleared⟩
    refine ⟨⟨sig, fun _ => ne⟩, fun g hg => ⟨cleared g hg, ?_⟩⟩
    intro eq
    subst g
    obtain ⟨_, same, le⟩ := m.guard_iff.mp hg
    exact Nat.not_le_of_lt (earlier same.symm) le
  · rintro ⟨sig, cleared⟩
    exact ⟨sig.1, fun g hg => (cleared g hg).1⟩

private theorem hide_maximal (ht : m.trace.Generated) {xs : List P} {x : P}
    (top : m.maximal xs x) : m.Possible (hide (m.least xs) x True) := by
  have normal := m.least_possible ht xs
  constructor
  · apply (ht.reaches_iff _).mpr
    rintro a b ab ⟨hb, ne⟩
    refine ⟨normal.1.closed a b ab hb, fun _ eq => ?_⟩
    subst a
    obtain ⟨y, hy, by'⟩ := hb
    have yx := (m.maximal_iff ht).mp top y hy (m.trace.trans ab by')
    subst y
    exact ne trivial (ht.antisymm by' ab)
  · rintro g ⟨cleared, ne⟩
    exact ⟨normal.2 g cleared, fun _ => ne⟩

theorem indispensable (ht : m.trace.Generated) {xs : List P} {x : P}
    (required : x ∈ m.basis xs) :
    ∃ bad, m.Possible bad ∧ ¬m.All bad xs ∧ m.AgreeBelow x (m.least xs) bad := by
  rcases m.basis_iff.mp required with ⟨hx, top⟩ | ⟨y, hy, hg⟩
  · exact ⟨_, m.hide_maximal ht top, fun all => (all x hx).1.2 trivial rfl,
      m.unchanged _ _ _⟩
  · refine ⟨hide (m.least xs) x False, ?_, fun all => ((all y hy).2 x hg).2 rfl,
      m.unchanged _ _ _⟩
    have normal := m.least_possible ht xs
    constructor
    · apply (ht.reaches_iff _).mpr
      intro a b ab hb
      exact ⟨normal.1.closed a b ab hb.1, fun h => h.elim⟩
    · exact fun a ha => ⟨normal.2 _ ha.1, fun _ => ha.2⟩

end Retirement
end Rhi
