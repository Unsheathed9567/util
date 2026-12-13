# LALR 学习路线与心智模型

> 目标：系统理解 LALR 算法，并能把它和 `modernc.org/y`、TiDB `goyacc`、`parser.y`、生成的 `parser.go`、语义动作构造 AST 的全流程对应起来。
>
> 适用场景：后续继续学习 yacc/goyacc、TiDB parser、LR 分析表生成、ACTION/GOTO/REDUCTION 表、语法分析到 AST 的构建。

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
如果 lookahead 是 + 或 $，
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
