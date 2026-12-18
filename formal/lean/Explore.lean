import Rhi

/-!
# RHI数学 01　待機をどこまで削れるか

Copy が sparse buffer をマップして点 C を発行する。
Compute は C を待ち、点 K を発行する。
次の Graphics はそのバッファを使い、元の待機リストは [C, K] である。

K が完了したなら、C も完了している。では C を消せるだろうか。

ここで二つの問いを分ける。
* 元のリストと全く同じ状況で Graphics が完了できるか。
* このリストを渡したとき、マッピングの検査を通るか。

後者では C と同じキュー上で C 以上の値を持つ点が必要になる。
まず、下の四通りの結果を見てほしい。
-/

open Rhi Rhi.Examples

def pointName : PairPoint → String
  | some _ => "C"
  | none => "K"

def waitCounts {P : Type} : Plan P → List Nat
  | .stop => []
  | .step waits rest => waits.length :: waitCounts rest

#eval do
  IO.println "待機リスト / [C, K] と同じ完了条件 / sparse mapping の検査"
  for ws in [[], [c], [k], [c, k]] do
    let same := graphics.sameCompletion [c, k] ws
    let accepted := graphics.admits [[c]] ws
    IO.println s!"{ws.map pointName} / {same} / {accepted}"

/-!
## 反例を作る

[K] は完了条件を保つが、検査を通らない。逆に [C] は検査を通るが、
C だけ完了して K が未完了の時点で Graphics を完了させてしまえる。
この「C だけ」という反例を一般化する。

待機リスト W のもとで必ず完了している点をすべて集めて F(W) と書く。
同じキューに先に提出された点と、W の各点から依存を遡って得る集合である。
F(W) はそれ自体が W を満たす最小の完了状態になる。
したがって、別のリスト V の点が一つでも F(W) に入っていなければ、
F(W) がそのまま「W なら進めて V では進めない」反例になる。
-/

#check indirect_wait
#check direct_only
#check History.equivalent_iff

/-!
## 最小値を証明する

候補点を F(W) の内側に限る。外側の点を待つと F(W) で進めなくなる。
内側に限ったあとは、あるキューを待つなら、そのキューで最も大きい候補値に
置き換えてよい。元の完了条件より厳しくならず、通っていた閾値検査も通る。
提出先自身の先行点はすでに完了条件に含まれるので、選ぶキューは残り二つ。
空、片方ずつ、両方の四候補で足りる。

さらに Graphics をもう一度提出してみよう。最後の Graphics は直前の
Graphics の完了を引き継ぐ。最後の二つの待機は両方とも消せる。
二つの実験では、三番目の提出に課す検査だけを変えている。
-/

#eval do
  IO.println "元の待機数 [0, 2, 3, 2] （計 7）"
  for (label, checks) in [("完了順序のみ", []), ("直接の待機も要求", [[c]])] do
    match (frame checks).optimize Trace.empty with
    | some p => IO.println s!"{label} {waitCounts p} （計 {p.cost}）"
    | none => IO.println s!"{label} 解なし"

/-!
後続の点をすべて未完了にしておけば、途中で生じた完了状態の違いは最後まで
見分けられる。後の提出で帳尻を合わせることはできない。これが一回ごとの
最小値を足してよい理由になる。下の MinimumCost は、そのコストを達成する
手順の存在と、すべての正しい手順に対する下限を両方含む。
-/

#print Schedule.MinimumCost
#check ordinary_minimum
#check sparse_minimum
#print axioms Trace.Generated.reaches_iff
#print axioms History.minimum
#print axioms Schedule.optimal
#print axioms ordinary_minimum
#print axioms sparse_minimum
