// node CheckObserver.mjs
// 作品の計算部分だけを読み込み、別の列挙で日記・候補数・応答を検査する。
import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {runInNewContext} from 'node:vm'

const html = readFileSync(new URL('./Observer.html', import.meta.url), 'utf8')
const [, js] = html.match(/<script id="model">([\s\S]*?)<\/script>/)
const M = runInNewContext(js + `
  ;({laws,orders,ledger,price,example,revision,fresh,release,assisted,won})
`)
const five = [0,1,2,3,4]
const code = p => p.join(',')
const all = n => Array.from({length:n}, (_,i) => i)
const digits = (i,n,k) => all(n).map(j => Math.floor(i / k**j) % k)

// 各組を「独立・左が先・右が先」の三択とし、最後に推移律でふるいにかける。
function independentOrders(n) {
  const xs = all(n), out = []
  const pairs = xs.flatMap(x => xs.filter(y => y>x).map(y => [x,y]))
  for (let i=0; i<3**pairs.length; i++) {
    const p = xs.map(x => 1 << x)
    const dirs = digits(i,pairs.length,3)
    pairs.forEach(([x,y],j) => {
      if (dirs[j]===1) p[y] |= 1 << x
      if (dirs[j]===2) p[x] |= 1 << y
    })
    if (xs.every(z => xs.every(y => !(p[z] >> y & 1) || !(p[y] & ~p[z])))) out.push(p)
  }
  return out
}
const laws = independentOrders(5)
assert.equal(laws.length,4231)
assert.deepEqual([...M.laws].map(code).sort(),laws.map(code).sort())
console.log('五軒の全半順序  4,231 通りが一致')

// 机の区切り 0,1,2 と各三件の点灯・配達を、最早時刻の式を使わずに実行する。
function possible(p,key) {
  const found = new Set(), visited = new Set()
  function walk(t,lit,mail) {
    const state = [t,lit,...mail].join(',')
    if (visited.has(state)) return
    visited.add(state)
    if (!mail.includes(-1)) { found.add(code(mail)); return }
    if (t<2) walk(t+1,lit,mail)
    for (let x=0; x<3; x++) {
      const bit = 1 << x
      if (!(lit & bit) && key[x]<=t && !(p[x] & ~(lit|bit))) walk(t,lit|bit,mail)
      if ((lit & bit) && mail[x]<0) walk(t,lit,mail.with(x,t))
    }
  }
  walk(0,0,[-1,-1,-1])
  return found
}
let checks=0
for (const p of independentOrders(3)) for (let i=0; i<27; i++) {
  const key = digits(i,3,3), possibleMail = possible(p,key)
  for (let j=0; j<27; j++) {
    const arrival = digits(j,3,3)
    const fits = key.every((t,x) => p.every((mask,y) => !(mask >> x & 1) || t<=arrival[y]))
    assert.equal(possibleMail.has(code(arrival)),fits)
    checks++
  }
}
console.log('三軒の開錠と到着  '+checks+' 件で実行可能性と不等式が一致')

// 開錠を古い順に適用する。未開錠の必要条件がなくなった時刻を記す。
function when(p,key) {
  const times = p.map(() => Infinity)
  for (const t of [...key].sort((a,b)=>a-b)) {
    if (!Number.isFinite(t)) break
    const still = key.reduce((m,k,i) => k>t ? m | (1 << i) : m,0)
    p.forEach((mask,y) => { if (!(mask & still) && times[y]===Infinity) times[y]=t })
  }
  return times
}
function slack(p,book) {
  let worst=0
  for (const {key,arrival} of book) {
    const times=when(p,key)
    for (const y of five) {
      if (arrival[y]<times[y]) return Infinity
      worst=Math.max(worst,arrival[y]-times[y])
    }
  }
  return worst
}
const free = [1,2,4,8,16], fork = [3,2,6,8,24]
const book = []
for (const t of [1,2,3,4,10,99]) {
  while (book.length<5*t) {
    const page = book.length
    const key = five.map(x => x===page%5 ? 1+Math.floor(page/5) : 0)
    book.push({key,arrival:when(fork,key).map(v => Math.max(v,2))})
  }
  const {pages,unknown,known} = M.ledger(t)
  assert.equal(JSON.stringify(pages),JSON.stringify(book.slice(-5)))
  const costs = laws.map(p => slack(p,book))
  assert.equal(unknown,costs.filter(Number.isFinite).length)
  assert.equal(known,costs.filter(b => b<=2).length)
  assert.equal(unknown,t<3 ? 4231:8)
  assert.equal(known,t<3 ? 4231:1)
  for (let mask=0; mask<8; mask++) {
    const p = M.example(mask)
    assert.equal(M.price(p,pages),slack(p,book))
    assert.equal(slack(p,book),mask===7 ? 2:Math.max(2,t))
  }
}
console.log('同じ消印  1, 2, 3, 4, 10, 99 周目で累積記録による推定と一致')

const journal = []
let last
for (let k=0; k<=10; k++) {
  const {p,pages,count} = M.revision(k)
  journal.push(...pages)
  const survivors = laws.filter(q => Number.isFinite(slack(q,journal)))
  assert.equal(count,survivors.length)
  assert(survivors.some(q => code(p)===code(q)))
  assert(survivors.every(q => q.every((mask,y) => !(mask & ~p[y]))))
  const size = p.reduce((s,mask) => s + five.filter(x=>mask>>x&1).length-1,0)
  assert.equal(size,10-k)
  assert.notEqual(size%2,last)
  last=size%2
  assert.equal(slack(free,journal),Math.min(k+1,10))
}
console.log('十度の訂正  55 晩の全てを同一の独立な街と共通上限 10 で再現')

// 同時開錠も含む一晩の 541 通りの手順を、残りが自由な全 86 状態で試す。
// 実際の候補は、この自由な部分順序の族を含んでいれば十分。
const plans = []
for (let n=1; n<=5; n++) for (let i=0; i<n**5; i++) {
  const time = digits(i,5,n)
  if (new Set(time).size===n) plans.push(all(n).map(t => five.filter(x => time[x]===t)))
}
assert.equal(plans.length,541)
const families = new Map()
function enumerate(roots) {
  const members = laws.filter(p => roots.every((x,j) =>
    five.every(y => Boolean(p[y] >> x & 1) === !roots.slice(0,j).includes(y))))
  assert.equal(members.length,[4231,219,19,3][roots.length])
  families.set(code(roots),{roots,members})
  if (roots.length<3) for (const x of five) if (!roots.includes(x)) enumerate([...roots,x])
}
enumerate([])
assert.equal(families.size,86)
let games = 0
for (const {roots,members} of families.values()) {
  for (const plan of plans) {
    let g = {...M.fresh(),roots,pool:members}
    for (const group of plan) {
      const old = g
      g = M.release(g,group)
      // 既に届いた手紙を変えず、過去の区間に新しく配達することもない。
      for (const y of five) {
        if (Number.isFinite(old.mail[y])) assert.equal(g.mail[y],old.mail[y])
        else assert(g.mail[y]>=old.tick)
      }
    }
    const kept = new Set(g.pool)
    const matching = members.filter(p => code(when(p,g.keys))===code(g.mail))
    assert.equal(matching.length,kept.size)
    assert(matching.every(p => kept.has(p)))
    if (roots.length<3) {
      const child = families.get(code(g.roots))
      assert.equal(child.roots.length,roots.length+1)
      assert(child.members.every(p => kept.has(p)))
    } else {
      assert(kept.size>=2)
    }
    games++
  }
}
let g=M.fresh()
for (const count of [219,19,3,2,1]) {
  g=M.assisted(g)
  assert.equal(g.pool.length,count)
  const compatible=laws.filter(p => slack(p,g.log)===0)
  assert.deepEqual([...g.pool].map(code).sort(),compatible.map(code).sort())
}
assert(M.won(g))
console.log('最後の鍵  '+games+' 通りの応答と五晩の解決を確認')
