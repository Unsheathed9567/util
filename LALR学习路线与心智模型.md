# LALR 学习路线与心智模型

> 目标：系统理解 LALR 算法，并能把它和 `modernc.org/y`、TiDB `goyacc`、`parser.y`、生成的 `parser.go`、语义动作构造 AST 的全流程对应起来。
>
> 适用场景：后续继续学习 yacc/goyacc、TiDB parser、LR 分析表生成、ACTION/GOTO/REDUCTION 表、语法分析到 AST 的构建。

---

## 算法命名与缩写解码（Abbreviation Decode）

> 本节专门拆开 `LR`、`SLR`、`LR(0)`、`LR(1)`、`LALR` 这些名字的**每个字母/数字代表什么**，不涉及算法细节（细节见后面的术语表）。

### 1. 两个基础字母：L 和 R

所有 `LR` 家族的名字都来自 Donald Knuth 1965 年的命名，两个字母固定含义：

| 字母 | 英文全称 | 中文 | 说明 |
|---|---|---|---|
| **L** | **Left-to-right** | 从左到右 | parser 从左往右扫描输入 token 流 |
| **R** | **Rightmost derivation in reverse** | 最右推导的逆过程 | 自底向上归约，等价于把某个最右推导倒着走一遍 |

所以：

```text
LR = Left-to-right, Rightmost derivation in reverse
   = 从左到右读输入 + 按最右推导的逆过程归约
```

**为什么是「最右推导的逆过程」**：自底向上分析每次把句柄（handle）归约成左部非终结符，这个归约序列倒过来看，正好是「每次都展开最右边的非终结符」的推导过程。

### 2. 括号里的数字：(0) 和 (1)

括号里的数字表示 **lookahead（向前看）的 token 个数**：

| 写法 | 全称 | 中文 | 决策时看几个 token |
|---|---|---|---|
| `LR(0)` | LR with **0** lookahead tokens | 不向前看的 LR | 0 个，只看当前状态 |
| `LR(1)` | LR with **1** lookahead token | 向前看 1 个的 LR | 1 个，当前状态 + 下一个 token |
| `LR(k)` | LR with **k** lookahead tokens | 向前看 k 个的 LR | k 个（理论推广，工程几乎只用 k=1） |

注意：`(1)` 不是「版本 1」，而是「向前看 1 个 token」。

### 3. 前缀字母：S 和 LA

在 `LR` 前面加的字母，表示对基本 LR 做了哪种改造：

| 前缀 | 英文全称 | 中文 | 改造内容 |
|---|---|---|---|
| **S** | **Simple** | 简单 | 用全局 `FOLLOW` 集粗略过滤 reduce，不做精确的 item 级 lookahead |
| **LA** | **Look-Ahead** | 向前看 | 保留 LR(1) 的 lookahead 信息，但把核心相同的 item 合并，控制状态数 |

### 4. 完整缩写展开表

| 缩写 | 完整英文 | 中文叫法 | 一句话命名逻辑 |
|---|---|---|---|
| `LR(0)` | LR with 0 lookahead | 零向前看 LR | 基础 LR，决策时不看下一个 token |
| `SLR` / `SLR(1)` | **S**imple **LR** | 简单 LR | LR(0) 骨架 + `FOLLOW` 集过滤（S = 用简单手段补 lookahead） |
| `LR(1)` | LR with 1 lookahead | 向前看 1 个的 LR | 每个 item 自带精确 lookahead，最精确但状态多 |
| `LALR` / `LALR(1)` | **LA**ook-**a**head **LR** | 向前看 LR | 合并相同核心的 LR(1) item，lookahead 取并集，工程折中 |

补充：
- `SLR` 有时写成 `SLR(1)`，因为它隐含用了 1 个 lookahead（来自 FOLLOW 集），但习惯上省略 `(1)`。
- `LALR` 同理常写成 `LALR(1)`，因为工程上只考虑 1 个 lookahead。

### 5. 名字的演变链（每步加了什么）

```text
LR(0)     从左到右 + 最右推导逆过程，0 lookahead
  ↓ 加 FOLLOW 集过滤
SLR       Simple LR：用全局信息粗略判断 reduce 时机
  ↓ 把 lookahead 做精确（放进 item 里）
LR(1)     每个进度自带精确 lookahead，状态爆炸
  ↓ 合并相同核心
LALR      Look-Ahead LR：状态数回到 LR(0) 级别，保留 lookahead 信息
```

一句话记忆：

```text
L  = 从左到右读
R  = 最右推导倒着走
0/1 = 看几个 token
S  = 用 FOLLOW 简单过滤
LA = 保留 lookahead 但合并状态
```

### 6. 常见误解

| 误解 | 正解 |
|---|---|
| 以为 `LR` 的 `L` 是「Leftmost derivation（最左推导）」 | `L` 是 Left-to-right **扫描**；最左/最右是推导方向，由 `R` 说明是「最右推导的逆」 |
| 以为 `SLR` 的 `S` 是「Scan（扫描）」或「Stack（栈）」 | `S` 是 **Simple**，指用全局 FOLLOW 这种简化手段 |
| 以为 `(1)` 是版本号或第 1 版 | 是 lookahead token 的**个数** |
| 以为 `LALR` 的 `LA` 是某个语言名或作者名 | `LA` 是 **Look-Ahead**，强调它保留了向前看信息 |
| 以为 SLR/LALR 是和 LR 完全不同的算法 | 它们都是 LR(0) 骨架 + 不同 lookahead 策略，属于同一个家族 |

---

## 术语表（Glossary）

> 本节集中解释全文及 LR/LALR 相关文档中出现的术语与符号。
> 每个术语按「定义 → 例子 → 易混点」组织，可单独查阅。
> 符号约定：`α`、`β`、`γ` 表示文法符号串（可为空）；`A`、`B` 表示非终结符；`a`、`b` 表示终结符或 lookahead；`X` 表示任意文法符号。

### A. 文法基础

#### A.1 文法（Grammar）
- **定义**：描述一门语言合法句子结构的形式规则集合，由「终结符、非终结符、产生式、开始符号」四部分组成。
- **例子**：本文反复使用的玩具文法：
  ```text
  S' -> E
  E  -> E + T
  E  -> T
  T  -> INT
  ```
- **易混点**：文法描述的是「语言长什么样」，不是「怎么解析」。同一个文法可以用 LR、LL、递归下降等不同算法解析。

#### A.2 终结符（Terminal）
- **定义**：不能再被展开的最小符号，即词法分析器输出的 token。
- **例子**：`INT`、`+`、`$`（EOF）。
- **易混点**：终结符对应的是 token **类型**，不是 token 的具体文本值。词法器把源文本 `123` 识别成 `INT` 这个终结符，并把值 `123` 放进语义值栈。

#### A.3 非终结符（Non-terminal）
- **定义**：可以出现在产生式左边、能被进一步展开的符号。
- **例子**：`E`、`T`、`S'`。
- **易混点**：非终结符**不会**出现在输入 token 流里，只存在于分析过程和栈中。

#### A.4 产生式（Production / Rule）
- **定义**：形如 `A -> α` 的规则，表示「非终结符 A 可以展开成符号串 α」。
- **例子**：`E -> E + T`、`T -> INT`。
- **易混点**：`->` 左边只能有一个非终结符（本文的文法都是上下文无关文法）；右边可以是终结符、非终结符或空串 ε。

#### A.5 开始符号（Start Symbol）
- **定义**：文法的入口非终结符，推导从这里开始。
- **例子**：原文法是 `E`，增强后变成 `S'`（见 A.6）。
- **易混点**：一个文法理论上可以有多个「看起来像入口」的符号，但 parser 只认增强后的那个。

#### A.6 增强文法 / 增广文法（Augmented Grammar）
- **定义**：在原文法上加一条新产生式 `S' -> S`（S 是原开始符号），并规定 S' 为新的开始符号。
- **例子**：`S' -> E` 加到原文法前面，编号常为 0。
- **为什么**：需要一个明确的「整个输入已解析完」状态，即 `S' -> E .`。看到它才能 accept（见 C.4）。
- **易混点**：S' **不是**原文法的一部分，是 parser 生成器自动加的；它不出现在任何用户规则中。

#### A.7 推导（Derivation）
- **定义**：从开始符号出发，反复用产生式展开非终结符，直到得到终结符串的过程。记作 `⇒`。
- **例子**：
  ```text
  E ⇒ E + T ⇒ T + T ⇒ INT + T ⇒ INT + INT
  ```
- **易混点**：推导是「展开」方向（从抽象到具体）；LR parser 走的是反方向（归约）。

#### A.8 最左推导 / 最右推导（Leftmost / Rightmost Derivation）
- **定义**：每一步总是展开**最左边** / **最右边**的非终结符。
- **例子**：`E ⇒ E + T ⇒ T + T ...` 每步展开左边第一个非终结符，是最左推导。
- **为什么重要**：**LR 中的 R 就是 Rightmost derivation in reverse**——LR parser 的归约序列，正好是某个最右推导的逆过程。
- **易混点**：最右推导的逆过程 ≠ 最左推导，别把 L 理解成推导方向。

#### A.9 句型 / 句子（Sentential Form / Sentence）
- **定义**：推导过程中出现的符号串叫句型；只含终结符的句型叫句子。
- **例子**：`E + T` 是句型，`INT + INT` 是句子。
- **易混点**：句型中可以同时含终结符和非终结符。

#### A.10 ε / 空产生式（Epsilon / Empty Production）
- **定义**：ε 表示空串；产生式 `A -> ε` 表示 A 可以什么都不产生。在 yacc 里常写成 `/*EMPTY*/`。
- **例子**：PostgreSQL `OptTemp` 规则里的 `| /*EMPTY*/ { $$ = RELPERSISTENCE_PERMANENT; }`。
- **易混点**：ε 不是终结符，它表示「没有符号」。计算 FIRST 集时如果 X 能推出 ε，则 ε 属于 FIRST(X)。

### B. LR 分析器的核心状态概念

#### B.1 LR
- **全称**：**L**eft-to-right, **R**ightmost derivation in reverse。
- **定义**：从左到右扫描输入，按最右推导的逆过程归约的一类自底向上分析方法。
- **易混点**：名字里没有「lookahead 个数」的含义；个数写在括号里，如 LR(0)、LR(1)。

#### B.2 lookahead（向前看符号）
- **定义**：输入流中**下一个还没读进来的** token，用于决定当前动作（尤其是能否 reduce）。
- **例子**：状态栈 `[0, 3]`、输入 `+ INT $` 时，lookahead 是 `+`。
- **易混点**（高频）：lookahead **不是**已经入栈的符号，**不是**栈顶符号，也**不是**即将归约出来的左部非终结符。它永远在输入流里。parser 的决策依据是「当前状态 + lookahead」，不是只看当前状态。

#### B.3 item（项目 / 书签）
- **定义**：产生式右边加一个圆点 `.`，表示「这条规则解析到哪一步了」。
- **例子**：`E -> E + T` 对应四个 item：
  ```text
  E -> . E + T    准备解析
  E -> E . + T    已解析 E，期待 +
  E -> E + . T    已看到 E +，期待 T
  E -> E + T .    完整看到，可归约
  ```
- **易混点**：item 是分析表构造期的概念，不是运行时栈里真正存的东西；运行时栈里存的是**状态编号**，而每个状态是「一组 item」。

#### B.4 完整 item（Completed Item）
- **定义**：圆点在最右端的 item，如 `E -> T .`，是 reduce 的候选。
- **易混点**：完整 item 只是「候选」，能不能真的 reduce 要看 lookahead（LR(0) 不看，SLR/LR(1)/LALR 要看）。

#### B.5 core（核心）
- **定义**：LR(1) item `[A -> α . β, a]` 中去掉 lookahead 后的部分 `A -> α . β`。
- **例子**：`[E -> E + T ., +]` 与 `[E -> E + T ., $]` 的核心相同，都是 `E -> E + T .`。
- **为什么重要**：LALR 的合并就是「核心相同 → 合并 item，lookahead 取并集」。

#### B.6 closure（闭包 / 展开期待）
- **定义**：对一个 item 集合，若其中某 item 的点后面是非终结符 B，就把 B 的所有产生式以点开头的形式加入集合，反复直到不再新增。
- **例子**：初始 `S' -> . E` 经 closure 得到：
  ```text
  S' -> . E
  E  -> . E + T
  E  -> . T
  T  -> . INT
  ```
- **易混点**：
  - LR(0) closure **不使用** `β`（点后非终结符后面的符号）；写成 `A -> α . B β` 只是为了完整表示 item 结构。
  - LR(1)/LALR closure **需要** `β`，用来算新 item 的 lookahead：`b ∈ FIRST(βa)`。

#### B.7 goto（转移函数，构造期）
- **定义**：`goto(I, X)`：取状态 I 中所有点后面是 X 的 item，把点右移一位，再取 closure，得到新状态。
- **例子**：`goto(I0, INT)` 得到 `I3: T -> INT .`。
- **易混点**：此处的 goto 是**构造分析表时**计算状态转移的函数，和运行时 reduce 后的 goto（见 C.3）是两个层面，但数学上对应同一个转移。

#### B.8 状态（State）/ I0
- **定义**：一组 item 的集合，表示 parser 所有可能的解析进度。状态编号 `I0, I1, ...`。
- **例子**：`I0` 是初始状态，包含增强开始规则的 closure。
- **易混点**：状态不是「读到某个 token 后的结果」，而是「在当前历史下所有可能路径的进度集合」。同一个状态可被多条路径到达（如 I3）。

#### B.9 LR(0) 状态自动机 / 状态图
- **定义**：以状态为节点、以 `goto(I, X)` 为边构成的有向图；用 BFS（广度优先搜索）枚举所有状态。
- **易混点**：这张图是**静态**的，构造一次即可；运行时 parser 只是在图上按表走，不再计算 closure/goto。

#### B.10 BFS（Breadth-First Search，广度优先搜索）
- **定义**：从初始状态出发，逐层展开未访问过的新状态直到收敛的算法。
- **用途**：构造 LR(0) 状态自动机时枚举全部状态。

### C. 运行时动作与表

#### C.1 shift（移进）
- **定义**：读入一个终结符 token，把它的语义值压入语义值栈、把目标状态压入状态栈，然后读下一个 token。
- **决策依据**：当前状态 + lookahead，查 ACTION 表得到 `shift J`。
- **易混点**：shift 只针对**终结符**；非终结符不能 shift。

#### C.2 reduce（归约）
- **定义**：当一条规则已完整匹配（完整 item），把它右部对应的若干状态弹出，压入左部非终结符，并**执行语义动作构造语义值**。
- **三个步骤**：
  ```text
  1. 弹出右部 α 对应的 |α| 个状态和语义值
  2. 执行语义动作，构造左部 A 的语义值
  3. 根据新栈顶状态和 A 查 GOTO，压入目标状态
  ```
- **决策依据**：SLR 用 `lookahead ∈ FOLLOW(A)`；LR(1)/LALR 用 item 自带的 lookahead 集合。
- **易混点**：reduce 不改 lookahead——弹栈后下一个 token 还是原来那个。

#### C.3 goto（运行时跳转）
- **定义**：reduce 之后，根据「弹栈后的栈顶状态」和「规则左部符号 A」查 GOTO 表得到新状态并压栈。
- **例子**：`goto(I0, T) = I2`。
- **易混点**：新状态由**弹栈后的栈顶**决定，不是由被弹出的状态决定（见文档 9.7 节）。

#### C.4 accept（接受）
- **定义**：看到增强规则完成 `S' -> S .` 且 lookahead 为 `$`，宣布解析成功。
- **易混点**：accept 不是 reduce，不产生语义值；它只表示输入流已被完整消耗且语法合法。

#### C.5 error（语法错误）
- **定义**：ACTION 表中没有任何可用动作时，parser 报错。

#### C.6 状态栈（State Stack）
- **定义**：存放状态编号的栈，栈顶状态代表当前解析进度。
- **易混点**：状态栈里只有编号（如 `[0, 1, 4, 3]`），不含符号本身；符号信息隐含在状态对应的 item 里。

#### C.7 语义值栈（Value Stack）
- **定义**：与状态栈平行，存放每个符号附带的语义值（如整数值、AST 节点指针）。
- **例子**：文档 19 节的 `valueStack`，MVP 里的 `yyS[yypt-k]`。
- **易混点**：状态栈和语义值栈**同步 push/pop**，深度始终一致。LALR 算法本身只管状态栈，语义值栈由语义动作使用。

#### C.8 ACTION 表
- **定义**：二维表 `ACTION[状态, 终结符]`，值为 `shift J` / `reduce A -> α` / `accept` / `error`。
- **构造规则**（见文档 18.3）：
  ```text
  状态 I --终结符 a--> J     ⇒ ACTION[I, a] = shift J
  [A -> α ., a] 在 I 中      ⇒ ACTION[I, a] = reduce A -> α
  [S' -> S ., $] 在 I 中     ⇒ ACTION[I, $] = accept
  ```
- **易混点**：ACTION 表的列只包含**终结符**（含 `$`）。

#### C.9 GOTO 表
- **定义**：二维表 `GOTO[状态, 非终结符]`，值为目标状态编号。
- **构造规则**：状态 I 有非终结符边到 J ⇒ `GOTO[I, A] = J`。
- **易混点**：GOTO 表的列只有**非终结符**；这和 ACTION 表互补。

#### C.10 REDUCTION 表 / 归约规则表
- **定义**：记录每条产生式的编号、左部符号、右部长度的辅助表，供 reduce 时弹出正确数量的状态并知道构造哪个左部。
- **例子**：MVP 里的 `yyReductions`，每项含「左部符号 + 右部长度」。
- **易混点**：它不是 ACTION/GOTO 那样的「状态×符号」二维表，而是按规则编号索引的线性表。

### D. lookahead 相关算法族

#### D.1 FIRST 集
- **定义**：`FIRST(X)` = 从符号 X 出发，第一个可能出现的**终结符**集合。
- **例子**：
  ```text
  FIRST(INT) = { INT }
  FIRST(E)   = { INT }
  ```
  真实语法里常有多个元素，如 PostgreSQL：
  ```text
  FIRST(OptTemp) = { TEMPORARY, TEMP, LOCAL, GLOBAL, UNLOGGED, ε }
  ```
- **易混点**：FIRST 是**静态集合**（「所有可能的开头」），lookahead 是**运行时那一个 token**。parser 拿唯一的 lookahead 去判断它属于哪个 FIRST/FOLLOW 集。

#### D.2 FOLLOW 集
- **定义**：`FOLLOW(A)` = 在语法中 A 后面可能出现哪些终结符（含 `$`）。
- **例子**：`FOLLOW(E) = { +, $ }`。
- **易混点**：FOLLOW 是**全局信息**，它只知道「A 后面一般能跟什么」，不知道「当前这个具体状态里 A 后面能跟什么」——这正是 SLR 粗糙的根源（见 D.3）。

#### D.3 SLR（Simple LR）
- **全称**：Simple LR。
- **定义**：LR(0) 状态骨架 + 用 FOLLOW 集过滤 reduce：
  ```text
  若状态里有 A -> α .
  且 lookahead ∈ FOLLOW(A)
  就 reduce A -> α
  ```
- **易混点**：S 指 Simple（用全局 FOLLOW 这种简化手段），不是 Simple Left-to-right。它比 LR(0) 精确，但仍不够精确。

#### D.4 LR(0)
- **定义**：item 里不带 lookahead；见到完整 item 就 reduce，不看下一个 token。
- **易混点**：太粗暴——可能在不该 reduce 的时候 reduce。文档 11 节用 `T -> INT .` 说明了这个问题。

#### D.5 LR(1)
- **定义**：item 形如 `[A -> α . β, a]`，每个解析进度自带一个精确的 lookahead `a`。
- **closure 规则**：
  ```text
  [A -> α . B β, a] 且 B -> γ
  ⇒ 加入 [B -> . γ, b]，其中 b ∈ FIRST(βa)
  ```
- **易混点**：精确但状态多——相同核心、不同 lookahead 的 item 会被拆成多个状态。

#### D.6 LALR / LALR(1)
- **全称**：**L**ook-**A**head **LR**。
- **定义**：合并核心相同的 LR(1) item，lookahead 取并集：
  ```text
  [E -> E + T ., +]  与  [E -> E + T ., $]
  ⇒ [E -> E + T ., {+, $}]
  ```
- **本质**：LR(0) 的状态数量 + LR(1) 风格的 lookahead 信息，是工程上的折中（bison/yacc/goyacc 默认采用）。
- **代价**：合并可能引入 LR(1) 没有的 reduce/reduce 冲突（见 D.8）。

#### D.7 lookahead 传播（Lookahead Propagation）
- **定义**：在已构造好的 LR(0) 状态骨架上，计算每个 item 在哪些 lookahead 下有效，而不显式构造完整 LR(1) 表。
- **代表算法**：DeRemer-Pennello 算法。
- **易混点**：这是「工程实现手法」，不是另一种独立文法分析方法；结果等价于 LALR。

#### D.8 冲突（Conflict）
- **shift/reduce 冲突**：同一状态、同一 lookahead 下既能 shift 又能 reduce。yacc/bison 默认选 shift。
- **reduce/reduce 冲突**：同一状态、同一 lookahead 下能按两条不同规则 reduce。通常视为语法错误。
- **易混点**：LALR 合并核心后可能产生 LR(1) 没有的冲突——这就是「表更小」的代价。

#### D.9 DeRemer-Pennello 算法
- **定义**：一种不显式构造 LR(1) 项目集、直接在 LR(0) 骨架上传播 lookahead 来生成 LALR 表的算法。
- **例子**：`modernc.org/y` 采用该思路。
- **易混点**：它是实现细节，初学阶段不必深入（文档 22 节明确说现在不要读其原始论文）。

### E. 语义值与 AST

#### E.1 语义值（Semantic Value）
- **定义**：附着在终结符或非终结符上的附加数据，如整数值、字符串、AST 节点指针。
- **易混点**：终结符的语义值由词法器填（如 `INT` 的值 `42`）；非终结符的语义值由语义动作构造。

#### E.2 `$$` 与 `$1`（yacc 语义动作记号）
- **定义**：在语义动作中，`$1`、`$2` ... 指产生式右部第 1、2 ... 个符号的语义值；`$$` 指本规则的归约结果（左部语义值）。
- **例子**：`Term: INT { $$ = &Literal{Value: $1.(int64)} };`
- **易混点**：`$1` 的个数与右部符号位置一一对应，包含非终结符。

#### E.3 AST（Abstract Syntax Tree，抽象语法树）
- **定义**：用树形结构表示程序语法结构的数据结构，节点是语法构造（如 `SelectStmt`、`Literal`）。
- **易混点**：AST 不是 LALR 算法产物，而是 reduce 时由**语义动作**构造的（文档 19 节重点）。LALR 只负责「何时归约、归约哪条规则」。

#### E.4 yacc / goyacc / modernc.org/y
- **yacc**：经典 LALR(1) 解析器生成器（Yet Another Compiler Compiler），生成 C 代码。
- **goyacc**：yacc 的 Go 移植版，TiDB 早期 parser 使用。
- **modernc.org/y**：Go 实现的 parser generator，TiDB 8.5 用它生成分析表，再由 `goyacc/main.go` 编码成 `yyParseTab`。
- **易混点**：它们是**工具**，不是算法；LALR 是算法，yacc 是采用该算法的代码生成器。

#### E.5 `parser.y` / `parser.go`
- **`parser.y`**：yacc 语法文件，写产生式和语义动作。
- **`parser.go`**：生成物，包含分析表和运行时 parser 循环。
- **易混点**：改语法要改 `.y` 并重新生成，不要直接改 `.go`（会被覆盖）。

#### E.6 `yyParseTab` / `yyGotoTab` / `yyReductions` / `yyVAL` / `yyS`
- **`yyParseTab`**：ACTION 表。
- **`yyGotoTab`**：GOTO 表。
- **`yyReductions`**：归约规则表（左部符号 + 右部长度）。
- **`yyVAL`**：当前归约结果的语义值。
- **`yyS[yypt-k]`**：语义值栈中倒数第 k 个值。
- **易混点**：这些是**生成代码里的变量名**，对应文档 20.1 的表格，不是理论术语。

### F. 符号与记号约定

| 符号 | 含义 | 例子 |
|---|---|---|
| `α` `β` `γ` | 任意文法符号串（可为空） | `A -> α . β` |
| `A` `B` | 非终结符 | `E`、`T` |
| `a` `b` | 终结符或 lookahead | `[A -> α ., a]` |
| `X` | 任意文法符号（终结或非终结） | `goto(I, X)` |
| `.` | item 中的圆点，表示解析进度 | `E -> E . + T` |
| `[A -> α . β, a]` | LR(1) item，带一个 lookahead | `[E -> E + T ., $]` |
| `⇒` | 推导 | `E ⇒ E + T` |
| `∈` | 属于集合 | `lookahead ∈ FOLLOW(E)` |
| `$` | EOF（输入结束标记） | `ACTION[I, $] = accept` |
| `ε` | 空串 | `A -> ε` |
| `I0` `I1` ... | 状态编号 | `goto(I0, INT) = I3` |
| `S'` | 增强开始符号 | `S' -> E` |

### G. 一组容易混淆的对照

| 对照 | 区别 |
|---|---|
| lookahead vs 栈顶符号 | lookahead 在输入流，栈顶符号已入栈 |
| item vs 状态 | item 是一条规则的进度；状态是一组 item |
| closure vs goto | closure 展开点后的非终结符；goto 移动点后再 closure |
| shift vs goto | shift 消费终结符 token；goto 是 reduce 后按非终结符跳转 |
| FIRST vs FOLLOW | FIRST 看「开头能是什么」；FOLLOW 看「后面能跟什么」 |
| SLR vs LR(1) | SLR 用全局 FOLLOW 过滤；LR(1) 用 item 自带的精确 lookahead |
| LR(1) vs LALR | LR(1) 保留所有不同 lookahead；LALR 合并相同核心、lookahead 取并集 |
| 算法 vs 语义动作 | LALR 只决定何时归约；AST 由归约时的语义动作构造 |
| 文法 vs 语言 | 文法是规则；语言是规则生成的句子集合 |

---

## 0. 先给结论：应该按什么顺序学

如果目标是看懂 TiDB / goyacc / `parser.y` 到 AST 的全流程，最值得学习的是：

```text
LALR(1) 分析算法
```

但不要一开始直接背“LALR 定义”。正确顺序是：

```text
文法规则
  ↓
推导 / 最右推导
  ↓
shift-reduce
  ↓
item（书签）
  ↓
closure（展开期待）
  ↓
goto（移动书签）
  ↓
LR(0) 状态图
  ↓
lookahead（决定 reduce 时机）
  ↓
SLR(1)
  ↓
LR(1)
  ↓
LALR(1)
  ↓
ACTION/GOTO/REDUCTION 表
  ↓
parser 运行
  ↓
语义动作构造 AST
```

一句话概括：

```text
LR(0) 学的是“parser 记住了哪些解析进度”；
SLR 学的是“用 FOLLOW 粗略决定 reduce”；
LR(1) 学的是“每个进度带精确 lookahead”；
LALR 学的是“把相同进度的 lookahead 合并，得到工程上可接受的表”。
```

---

## 1. 总心智模型

可以把 LR parser 想象成一个“带着很多书签读输入的人”。

文法规则像菜谱：

```yacc
E:
    E "+" T
|   T
;
```

item 是菜谱上的书签：

```text
E -> E . + T
```

意思是：

```text
我已经看到了 E，
接下来期待 +
```

状态是一组书签：

```text
I4:
    E -> E + . T
    T -> . INT
```

意思是：

```text
parser 当前有多条可能的解析路径，
每个书签记录其中一条路径走到哪里了。
```

核心动作：

| 动作 | 含义 |
|---|---|
| `shift` | 读一个终结符 token，把书签往前推 |
| `reduce` | 一条规则完整看到了，把它合成左部非终结符 |
| `goto` | reduce 后，根据左部符号进入新状态 |
| `lookahead` | 下一个 token，用来决定能不能 reduce |
| `accept` | 增强开始规则完成，整个输入解析成功 |

LALR 要解决的问题是：

```text
哪些状态下、遇到哪些 lookahead，可以 reduce？
```

---

## 2. 第一层：文法和推导

先建立最基本的语法概念。

### 2.1 产生式

例如：

```yacc
E:
    E "+" T
|   T
;

T:
    INT
;
```

这里：

- `E`、`T` 是非终结符；
- `INT`、`+` 是终结符；
- `E -> E + T` 是产生式。

### 2.2 推导

输入：

```text
INT + INT
```

从开始符号 `E` 推导：

```text
E
⇒ E + T
⇒ T + T
⇒ INT + T
⇒ INT + INT
```

这是从开始符号展开到输入串。

LR parser 做的是反方向：

```text
INT + INT
⇒ T + INT
⇒ E + INT
⇒ E + T
⇒ E
```

这就是**最右推导的逆过程**。

---

## 3. 第二层：LR 是什么意思

LR 的三个部分：

```text
L = Left-to-right
    从左到右读输入

R = Rightmost derivation in reverse
    按最右推导的逆过程归约

1 = 一个 lookahead token
    看下一个 token 决定动作
```

所以 LALR(1) 的含义是：

```text
从左到右读 token，
用最右推导的逆过程归约，
并根据当前状态 + 下一个 token 决定动作。
```

注意：

```text
lookahead 不是已经入栈的 token，
而是输入流中下一个还没读进来的 token。
```

---

## 4. 第三层：shift / reduce / goto

parser 运行时有：

```text
状态栈
语义值栈
输入 token 流
```

例如输入：

```text
INT + INT $
```

其中 `$` 表示 EOF。

初始：

```text
状态栈: [0]
输入:   INT + INT $
```

### 4.1 shift

读一个终结符 token，压栈。

```text
shift INT
```

状态变成：

```text
状态栈: [0, 3]
输入:   + INT $
```

### 4.2 reduce

当 parser 看到：

```text
T -> INT .
```

表示 `INT` 已经完整组成一个 `T`，可以做：

```text
reduce T -> INT
```

它要做三件事：

1. 弹出右部 `INT` 对应的状态；
2. 根据左部 `T` 查 goto；
3. 进入新状态。

### 4.3 goto

reduce 后进入的新状态不是靠读输入，而是靠非终结符跳转：

```text
goto(state, T)
```

例如：

```text
弹栈后状态是 0
goto(0, T) = 2
```

于是：

```text
状态栈: [0, 2]
```

---

## 5. 第四层：item 是 LR 的核心

item 就是：

```text
产生式右边加一个点
```

例如：

```yacc
E: E "+" T
```

对应四个 item：

```text
E -> . E + T
E -> E . + T
E -> E + . T
E -> E + T .
```

点表示：

```text
我已经解析到这条规则的哪里了
```

### 5.1 item 的四个阶段

| item | 含义 |
|---|---|
| `E -> . E + T` | 准备解析 `E + T` |
| `E -> E . + T` | 已解析出 `E`，期待 `+` |
| `E -> E + . T` | 已看到 `E +`，期待 `T` |
| `E -> E + T .` | `E + T` 完整看到，可以归约 |

最后一种叫：

```text
完整 item
```

它是 reduce 的候选。

---

## 6. 第五层：增强文法

LR parser 会自动加一条规则：

```yacc
S':
    E
;
```

原文法：

```text
0: S' -> E
1: E -> E + T
2: E -> T
3: T -> INT
```

为什么加 `S'`？

因为需要一个明确状态表示：

```text
整个输入已经解析完成
```

这个状态就是：

```text
S' -> E .
```

看到它，就 accept。

---

## 7. 第六层：closure，也就是展开期待

初始 item：

```text
S' -> . E
```

点后面是 `E`，而 `E` 是非终结符。

意思是：

```text
为了解析 E，我还需要准备解析 E 的产生式
```

所以加入：

```text
E -> . E + T
E -> . T
```

又看到：

```text
E -> . T
```

点后面是 `T`，也是非终结符，所以继续加入：

```text
T -> . INT
```

于是初始状态：

```text
I0:
    S' -> . E
    E  -> . E + T
    E  -> . T
    T  -> . INT
```

这就是 closure。

### 7.1 closure 算法

伪代码：

```text
closure(I):
    把所有 item 放进集合 I

    重复：
        对 I 中每个 item:
            如果 A -> α . B β
            且 B 是非终结符

            对每条 B -> γ:
                加入 B -> . γ

    直到没有新 item
```

注意：在 LR(0) closure 中，`β` 不参与计算；只要点后面是非终结符 `B`，就展开 `B` 的产生式。这里写成 `A -> α . B β`，只是为了完整表示 item 的结构，说明 `B` 后面可能还接其它符号，但 LR(0) 不跟踪 lookahead，所以不会使用 `β`。

`β` 会在 LR(1) / LALR closure 中发挥作用，用来计算新 item 的 lookahead：

```text
如果 [A -> α . B β, a] 在状态中
且 B -> γ

那么加入：
[B -> . γ, b]

其中 b ∈ FIRST(βa)
```

例如：

```text
[S -> . E + T, $]
E -> T
```

这里 `B = E`，`β = +T`，`a = $`。

因为：

```text
FIRST(βa) = FIRST(+T$) = { + }
```

所以加入：

```text
[E -> . T, +]
```

而如果 item 是：

```text
[S -> . E, $]
```

此时 `β` 为空：

```text
FIRST(βa) = FIRST($) = { $ }
```

所以加入：

```text
[E -> . T, $]
```

一句话：

```text
点后面是非终结符，就展开它的产生式。
```

---

## 8. 第七层：goto，也就是移动书签

有了状态 `I0`，要看如果再看到一个符号 `X`，会进入哪个状态。

goto 算法：

```text
goto(I, X):
    找出 I 中所有点后面是 X 的 item
    把点向右移动一位
    再取 closure
```

### 8.1 goto(I0, E)

`I0` 中点后面是 `E` 的 item：

```text
S' -> . E
E  -> . E + T
```

移动点：

```text
S' -> E .
E  -> E . + T
```

得到：

```text
I1:
    S' -> E .
    E  -> E . + T
```

### 8.2 goto(I0, T)

点后面是 `T`：

```text
E -> . T
```

移动：

```text
E -> T .
```

得到：

```text
I2:
    E -> T .
```

### 8.3 goto(I0, INT)

点后面是 `INT`：

```text
T -> . INT
```

移动：

```text
T -> INT .
```

得到：

```text
I3:
    T -> INT .
```

---

## 9. 第八层：LR(0) 状态自动机

不断执行：

```text
对每个状态 I
    对每个可能的符号 X
        算 goto(I, X)
        如果新状态没见过，就加入队列
```

最终得到：

```text
I0:
    S' -> . E
    E  -> . E + T
    E  -> . T
    T  -> . INT

I1:
    S' -> E .
    E  -> E . + T

I2:
    E -> T .

I3:
    T -> INT .

I4:
    E -> E + . T
    T -> . INT

I5:
    E -> E + T .
```

状态图：

```text
      E
I0 ─────→ I1
 │          │
 │ T        │ +
 ▼          ▼
I2         I4
            │
            │ T
            ▼
           I5

I0 ── INT ──→ I3
I4 ── INT ──→ I3
```

### 9.7 用状态图走一遍 `INT + INT`

输入：

```text
INT + INT EOF
```

状态栈中只记录状态编号，语义值栈此处省略。

```text
[0]             看到 INT
↓ shift INT
[0, 3]          I3: T -> INT .
↓ reduce T -> INT
[0]             goto(I0, T) = I2
↓
[0, 2]          I2: E -> T .
↓ reduce E -> T
[0]             goto(I0, E) = I1
↓
[0, 1]          看到 +
↓ shift +
[0, 1, 4]       I4: E -> E + . T, T -> . INT
↓ 看到 INT
↓ shift INT
[0, 1, 4, 3]    I3: T -> INT .
↓ reduce T -> INT
[0, 1, 4]       goto(I4, T) = I5
↓
[0, 1, 4, 5]    I5: E -> E + T .
↓ reduce E -> E + T
[0]             goto(I0, E) = I1
↓
[0, 1]          EOF，accept
```

这个过程体现了 LR parser 的关键特征：

- `shift` 由当前状态和终结符 lookahead 决定；
- `goto` 由 reduce 后的栈顶状态和规则左部符号决定；
- 同一个状态 `I3` 可以被多条路径到达；
- reduce 后去哪里，不由 `I3` 自己决定，而由弹栈后的栈顶状态决定。

### 9.8 状态图一句话总结

这张图表示：

```text
I0 是起点；
E/T/INT/+ 是状态之间的转移符号；
终结符边运行时叫 shift；
非终结符边运行时叫 goto；
I2/I3/I5 是 reduce 状态；
同一个 I3 可以被多条路径到达，上下文由状态栈保存。
```

---

## 10. 第九层：从 LR(0) 图读表

### 10.1 终结符边 → ACTION shift

```text
I0 --INT--> I3
```

读作：

```text
ACTION[I0, INT] = shift I3
```

```text
I1 --+--> I4
```

读作：

```text
ACTION[I1, +] = shift I4
```

### 10.2 非终结符边 → GOTO

```text
I0 --E--> I1
```

读作：

```text
GOTO[I0, E] = I1
```

```text
I4 --T--> I5
```

读作：

```text
GOTO[I4, T] = I5
```

### 10.3 完整 item → reduce

```text
I2: E -> T .
```

读作：

```text
reduce E -> T
```

```text
I3: T -> INT .
```

读作：

```text
reduce T -> INT
```

```text
I5: E -> E + T .
```

读作：

```text
reduce E -> E + T
```

### 10.4 accept

```text
I1: S' -> E .
```

读作：

```text
accept
```

---

## 11. 第十层：LR(0) 的问题

LR(0) 有个大问题。

对于完整 item：

```text
I3: T -> INT .
```

LR(0) 会说：

```text
不管下一个 token 是什么，都可以 reduce T -> INT
```

这太粗暴。

例如输入：

```text
INT + INT
```

第一个 `INT` 后面是 `+`，可以 reduce 成 `T`。

但如果下一个 token 是非法符号，就不应该 reduce，而应该 error。

所以我们需要 lookahead。

---

## 12. 第十一层：lookahead 是什么

lookahead 是：

```text
当前输入流里的下一个 token
```

比如：

```text
状态栈: [0, 3]
输入:   + INT $
```

当前 lookahead 是：

```text
+
```

parser 做决策时看的是：

```text
当前状态 + lookahead
```

而不是只看当前状态。

---

## 13. 第十二层：FIRST / FOLLOW / SLR

### 13.1 FIRST 集

`FIRST(X)` 表示：

```text
从符号 X 出发，第一个可能出现的终结符集合
```

例如：

```text
FIRST(INT) = { INT }
FIRST(T)   = { INT }
FIRST(E)   = { INT }
```

### 13.2 FOLLOW 集

`FOLLOW(A)` 表示：

```text
在语法中，A 后面可能出现哪些 token
```

例如：

```text
FOLLOW(E) = { +, $ }
```

### 13.3 SLR 的做法

SLR 的想法：

```text
如果状态里有 A -> α .
并且 lookahead 属于 FOLLOW(A)
就 reduce A -> α
```

例如看到：

```text
E -> T .
```

SLR 会说：

```text
如果 lookahead ∈ FOLLOW(E)，也就是 lookahead 是 + 或 $，
就 reduce E -> T
```

这比 LR(0) 精确很多。

### 13.4 SLR 的粗糙点

`FOLLOW(A)` 是全局信息。

它只知道：

```text
A 后面一般能跟什么
```

但不知道：

```text
在当前这个具体状态里，A 后面能跟什么
```

所以有些语法 SLR 解决不了。

于是需要 LR(1)。

---

## 14. 第十三层：LR(1) item

LR(1) item 长这样：

```text
[A -> α . β, a]
```

其中：

- `A -> α . β` 是原来的 item；
- `a` 是 lookahead。

例如：

```text
[E -> E + T ., +]
[E -> E + T ., $]
```

意思是：

```text
E -> E + T 这个归约，
只在 lookahead 是 + 或 $ 时有效。
```

这比 SLR 精确得多。

但这两个 item 为什么恰好带 `+` 和 `$`？它们看起来「凭空出现」，其实是一整条传播链的结果。14.1 先给出 LR(1) closure 规则，14.2 再把 `+` 和 `$` 从 I0 一路传到 I5 的过程完整走一遍。

### 14.1 LR(1) closure

如果有：

```text
[A -> α . B β, a]
```

并且：

```text
B -> γ
```

那么加入：

```text
[B -> . γ, b]
```

其中：

```text
b ∈ FIRST(βa)
```

意思是：

```text
B 后面会接 β，再接 a。
所以 B 产生式的 lookahead 应该来自 FIRST(βa)。
```

### 14.2 为什么这两个 item 的 lookahead 是 `+` 和 `$`：完整传播链

先看结论：第 14 节开头的两个 item **不在 I0**，它们出现在 I5；`+` 和 `$` 也不是凭空写的，而是从 I0 一路传下来的。

用第 22 节的玩具文法：

```text
0: S' -> E
1: E  -> E + T
2: E  -> T
3: T  -> INT
```

#### 第一步：I0 只有初始 lookahead `$`

LR(1) 从增强规则起步，初始 item 只有一个：

```text
I0: [S' -> . E, $]
```

`$` 是 EOF——增强规则 `S' -> E` 只在输入全部结束时归约，所以初始 lookahead 是 `$`。

#### 第二步：closure 算出 `+`（对应 14.1）

对 `[S' -> . E, $]` 做 closure：点后是 E（非终结符），β 为空，a 为 `$`：

```text
FIRST(βa) = FIRST($) = { $ }
```

加入：

```text
[E -> . E + T, $]
[E -> . T, $]
```

再对 `[E -> . E + T, $]` 做 closure：点后还是 E，但这次 β = `+ T`、a = `$`：

```text
FIRST(βa) = FIRST(+T$) = { + }
```

加入：

```text
[E -> . E + T, +]
[E -> . T, +]
```

继续对 `[E -> . T, $]` 和 `[E -> . T, +]` 展开 T，得到 `[T -> . INT, $]` 和 `[T -> . INT, +]`。于是 I0 完整状态：

```text
I0:
    [S' -> . E, $]
    [E -> . E + T, $]
    [E -> . E + T, +]
    [E -> . T, $]
    [E -> . T, +]
    [T -> . INT, $]
    [T -> . INT, +]
```

注意：`+` 是在 I0 的 closure 里**第一次出现**的，但此时只有 `. E + T` 这种 item，还没有 `E + T .`。

#### 第三步：goto 把 lookahead 原样带下去

第 8 节的 goto 算法是「点右移 + closure」，那是 **LR(0) 版本，没有 lookahead 参数**。LR(1) 下要补一条规则：

```text
LR(1) goto：点右移 + lookahead 原样继承 + closure
```

「继承」就是：老 item 带什么 lookahead，点右移后的新 item 还带什么。

```text
goto(I0, E) → I1：
    [S' -> E ., $]
    [E -> E . + T, $]   ← $ 继承
    [E -> E . + T, +]   ← + 继承

goto(I1, +) → I4：
    [E -> E + . T, $]   ← $ 继承
    [E -> E + . T, +]   ← + 继承
    [T -> . INT, $]     ← 从 [E -> E + . T, $] 用 FIRST($) 算出
    [T -> . INT, +]     ← 从 [E -> E + . T, +] 用 FIRST(+) 算出

goto(I4, T) → I5：
    [E -> E + T ., $]   ← 14 节开头的 item
    [E -> E + T ., +]   ← 14 节开头的 item
```

到 I5 才出现圆点在最右的完整 item，也就是第 14 节开头的那两个。

#### 传播链一览

```text
[S' -> . E, $]                          I0，唯一初始 lookahead
      │ closure: FIRST(+T$) = {+}
      ▼
[E -> . E + T, $] + [E -> . E + T, +]   I0，+ 第一次出现
      │ goto(E)：lookahead 继承
      ▼
[E -> E . + T, $] + [E -> E . + T, +]   I1
      │ goto(+)：lookahead 继承
      ▼
[E -> E + . T, $] + [E -> E + . T, +]   I4
      │ goto(T)：lookahead 继承
      ▼
[E -> E + T ., $] + [E -> E + T ., +]   I5 ← 14 节开头的两个
```

#### 两种传播方式

| 方式 | 动作 | lookahead 怎么处理 |
|---|---|---|
| **closure** | 点后是非终结符，展开它的产生式 | **新算**：`b ∈ FIRST(βa)`（14.1） |
| **goto** | 点右移进入新状态 | **继承**：原样带走（第 8 节是 LR(0) 版，这里补的是 LR(1) 继承规则） |

#### 为什么单看 14.1 会困惑

- 起点 `$` 来自第 6 节的增强文法；
- `+` 来自 I0 的 closure：`FIRST(+T$) = {+}`（14.1）；
- 之后靠 goto 的 lookahead 继承一路传到 I5。

所以整条链 = **增强文法（第 6 节）+ closure（14.1）+ goto 点右移（第 8 节）+ lookahead 继承（本节补的规则）**。14.1 只覆盖其中「closure 算 `+`」那一步，单看它自然不知道那两个 item 为什么长这样。

#### 顺带看 SLR 为什么在这个例子里「看不出差别」

这个玩具文法里 `FOLLOW(E) = {+, $}`，恰好等于 I5 算出的 lookahead 集合，所以第 14 节说「比 SLR 精确」在这里看不出优势。一般文法里 LR(1) 的 lookahead 是**状态相关**的，通常比全局 `FOLLOW` 小——那才是 SLR 解决不了、LR(1) 能解决的情况。

---

## 15. 第十四层：LR(1) 太强但太大

LR(1) 很精确，但状态数量可能爆炸。

因为不同 lookahead 会把相同核心拆成多个状态。

例如：

```text
[E -> E + T ., +]
[E -> E + T ., $]
```

它们的核心一样：

```text
E -> E + T .
```

只是 lookahead 不同。

LR(1) 会把它们当成不同 item 处理，状态会变多。

---

## 16. 第十五层：LALR 的核心思想

LALR 说：

```text
这些 item 核心一样，只是 lookahead 不同，能不能合并？
```

于是合并：

```text
[E -> E + T ., +]
[E -> E + T ., $]
```

变成：

```text
[E -> E + T ., {+, $}]
```

这就是 LALR：

```text
相同核心的 LR(1) item 合并，
lookahead 取并集。
```

所以 LALR 可以理解为：

```text
LR(0) 状态数量
+
LR(1) 风格的 lookahead 信息
```

---

## 17. LALR 为什么可能冲突

合并会丢失信息。

原本两个 LR(1) 状态可能分别是：

```text
状态 A:
    [X -> a ., +]

状态 B:
    [X -> a ., $]
```

它们核心一样，可以合并。

但如果另一个规则是：

```text
[Y -> a ., $]
```

合并后可能变成：

```text
[X -> a ., +]
[X -> a ., $]
[Y -> a ., $]
```

这时在 `$` 上就同时有：

```text
reduce X -> a
reduce Y -> a
```

产生 reduce/reduce 冲突。

这就是 LALR 的代价：

```text
表比 LR(1) 小，
但可能引入 LR(1) 没有的冲突。
```

---

## 18. 第十六层：LALR 表怎么生成

### 18.1 第一步：构造 LR(0) 状态骨架

也就是前面讲的：

```text
closure + goto + BFS
```

得到：

```text
I0, I1, I2, ...
```

### 18.2 第二步：给 item 传播 lookahead

对每个状态中的每个 item，算出：

```text
这个 item 在哪些 lookahead 下有效
```

工程中常用 DeRemer-Pennello 算法，不显式构造完整 LR(1) 表。

`modernc.org/y` 就是这个思路。

### 18.3 第三步：填 ACTION 表

对每个状态 `I`：

#### 终结符转移

如果有：

```text
I --token--> J
```

则：

```text
ACTION[I, token] = shift J
```

#### 完整 item

如果有：

```text
[A -> α ., a]
```

则：

```text
ACTION[I, a] = reduce A -> α
```

#### 增强规则

如果有：

```text
[S' -> S ., $]
```

则：

```text
ACTION[I, $] = accept
```

### 18.4 第四步：填 GOTO 表

如果有：

```text
I --非终结符 A--> J
```

则：

```text
GOTO[I, A] = J
```

---

## 19. 第十七层：运行时怎么使用这些表

parser 运行时：

```text
stateStack = [0]
valueStack = []
lookahead = 下一个 token
```

循环：

```text
act = ACTION[stateStack.top][lookahead]

if act == shift:
    push lookahead 的语义值
    push 目标状态
    读下一个 token

elif act == reduce A -> α:
    pop |α| 个状态和语义值
    执行语义动作，构造 A 的语义值
    nextState = GOTO[stateStack.top][A]
    push A 的语义值
    push nextState

elif act == accept:
    解析完成

else:
    语法错误
```

重点：

```text
LALR 算法本身只决定怎么解析。
AST 是 reduce 时由语义动作构造的。
```

例如 MVP 中：

```yacc
Term:
    INT
    { $$ = &Literal{Value: $1.(int64)} }
;
```

意思是：

```text
reduce Term -> INT 时，创建 Literal 节点
```

---

## 20. 项目里的对应关系

### 20.1 MVP 项目

项目路径：

```text
/home/groot/Distribute/yacc-ast-mvp
```

对应关系：

| 概念 | MVP 中体现 |
|---|---|
| `yyParseTab` | ACTION 表 |
| `yyGotoTab` | GOTO 表 |
| `yyReductions` | 每条规则：左部符号 + 右部长度 |
| `yyS[yypt-k]` | 语义值栈 |
| `yyVAL` | 当前归约结果 |
| `[shift]` / `[reduce]` / `[goto]` | parser 运行轨迹 |

查看运行轨迹：

```bash
cd /home/groot/Distribute/yacc-ast-mvp
YACC_DEBUG=1 /home/groot/Distribute/.toolchain/go/bin/go run . 'SELECT 1 + 20 - 3 FROM t'
```

### 20.2 TiDB

TiDB 中：

```text
modernc.org/y
    生成 LR/LALR 分析表

TiDB goyacc/main.go
    把 p.Table 编码成 yyParseTab
    把规则编码成 yyReductions

parser.go
    真正运行的 LALR parser

parser.y 的语义动作
    构造 AST
```

---

## 21. 建议学习顺序

### level 1：文法和推导

掌握：

```text
终结符
非终结符
产生式
最左推导
最右推导
```

目标：

```text
能把一个输入串从开始符号推导出来。
```

---

### level 2：item

掌握：

```text
A -> α . β
```

目标：

```text
知道点代表解析进度。
```

---

### level 3：closure

掌握：

```text
点后面是非终结符，就展开它的产生式。
```

目标：

```text
能手工算 closure。
```

---

### level 4：goto

掌握：

```text
移动点 + closure
```

目标：

```text
能从状态 I 和符号 X 算出新状态。
```

---

### level 5：LR(0) 自动机

掌握：

```text
初始 closure
BFS 求 goto
状态去重
```

目标：

```text
能画出小文法的 LR(0) 状态图。
```

---

### level 6：LR(0) 的不足

掌握：

```text
LR(0) 不知道 reduce 的 lookahead。
```

目标：

```text
理解为什么需要 lookahead。
```

---

### level 7：FIRST / FOLLOW / SLR

掌握：

```text
FOLLOW(A) 决定 A -> α 可能后面跟什么。
```

目标：

```text
理解 SLR 如何减少错误 reduce。
```

---

### level 8：LR(1)

掌握：

```text
[A -> α . β, a]
```

目标：

```text
理解为什么 LR(1) 精确但状态多。
```

---

### level 9：LALR

掌握：

```text
合并相同核心，lookahead 取并集。
```

目标：

```text
理解 LALR 为什么是工程折中。
```

---

### level 10：表生成和 AST

掌握：

```text
ACTION/GOTO/REDUCTION
语义动作
$$
AST 节点构造
```

目标：

```text
能把 parser 表和 AST 构造串起来。
```

---

## 22. 当前阶段不要做什么

现在不要急着读：

```text
modernc.org/y 全部源码
Bison 全部源码
DeRemer-Pennello 原始论文
```

这些东西很有价值，但现在会淹没主线。

现在最重要的是能手工完成：

给定文法：

```text
S' -> E
E -> E + T
E -> T
T -> INT
```

自己算出：

1. closure；
2. goto；
3. 所有 LR(0) 状态；
4. 哪些状态可以 shift；
5. 哪些状态可以 reduce；
6. 哪些状态可以 accept；
7. `INT + INT` 的状态栈变化。

如果能做到这一步，后面 LALR 的 lookahead 传播就容易多了。

---

## 23. 一句话总结

```text
LR(0)：parser 记住了哪些解析进度。
SLR：用 FOLLOW 粗略决定 reduce。
LR(1)：每个进度带精确 lookahead。
LALR：把相同进度的 lookahead 合并，得到工程上可接受的表。
```

下一步最适合：

```text
完整手算一遍 LR(0) 状态构造，
并用 INT + INT 走一遍状态栈。
```
