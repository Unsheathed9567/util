# LR(0) 状态构造：closure、move、goto 与 BFS 算法

> 本文整理 LR(0) 分析器状态构造的核心算法。  
> 重点回答三个问题：
>
> 1. `closure` 怎么做？
> 2. `goto` 为什么等于 `closure(move(I, X))`？
> 3. LR(0) 状态图为什么可以看成从 `I0` 出发的 BFS？

---

## 1. 文档定位

本文是学习 LALR 算法的前置笔记，聚焦 LR(0) 分析器状态构造。阅读本文后，应能回答以下问题：

- `closure` 为什么能展开 item？
- `goto` 为什么等于 `closure(move(I, X))`？
- LR(0) 状态图为什么可以看成从 `I0` 出发的 BFS？
- LR(0) 为什么只能确定状态骨架，而不能确定精确的 reduce 时机？

本文中的关键约定如下：

- `closure(I)` 用来展开点后面的非终结符；
- `move(I, X)` 用来把点越过符号 `X`；
- `goto(I, X) = closure(move(I, X))`；
- `visited` 比较的是 item 集合，不是状态编号；状态编号只是发现顺序；
- 遍历点后面的符号时，应取符号集合，同一个符号只处理一次；
- 无论目标状态是否已有状态编号，都要记录转移 `I --X--> J`；
- `β` 在 LR(0) closure 中不参与计算，但在 LR(1) / LALR closure 中用于计算 lookahead。

---

## 2. 基本概念

### 2.1 item

item 是“带点的产生式”：

```text
A -> α . β
```

点 `.` 表示当前解析进度。

例如对于产生式：

```yacc
E:
    E "+" T
;
```

有四个 item：

```text
E -> . E + T
E -> E . + T
E -> E + . T
E -> E + T .
```

含义分别是：

| item | 含义 |
|---|---|
| `E -> . E + T` | 准备开始解析 `E + T` |
| `E -> E . + T` | 已经看到 `E`，期待 `+` |
| `E -> E + . T` | 已经看到 `E +`，期待 `T` |
| `E -> E + T .` | `E + T` 已完整看到，是归约候选 |

### 2.2 closure

closure 的作用是：

> 如果点后面是非终结符，就把它所有可能的产生式展开成新的 item。

### 2.3 move

move 的作用是：

> 把所有点后面正好是 `X` 的 item，把点向右移动一位。

### 2.4 goto

goto 的作用不是单纯移动点，而是：

```text
goto(I, X) = closure(move(I, X))
```

也就是：

1. 先把点越过 `X`；
2. 再对新 item 做 closure。

---

## 3. closure 算法

### 3.1 伪代码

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

### 3.2 β 在 LR(0) 中有没有用

在 **LR(0) closure** 中，`β` 不参与计算。

只要点后面是非终结符 `B`，就展开：

```text
B -> γ
```

变为：

```text
B -> . γ
```

写成 `A -> α . B β` 只是为了完整表示 item 的结构，说明 `B` 后面可能还接其它符号。

但是在 **LR(1) / LALR closure** 中，`β` 非常重要，因为它决定新 item 的 lookahead：

```text
如果 [A -> α . B β, a] 在状态中
且 B -> γ

那么加入：
[B -> . γ, b]

其中 b ∈ FIRST(βa)
```

例如：

```text
[E -> . T + T, $]
T -> INT
```

这里：

```text
B = T
β = + T
a = $
```

因为：

```text
FIRST(βa) = FIRST(+T$) = { + }
```

所以加入：

```text
[T -> . INT, +]
```

而如果 item 是：

```text
[E -> . T, $]
```

此时 `β` 为空：

```text
FIRST(βa) = FIRST($) = { $ }
```

所以加入：

```text
[T -> . INT, $]
```

---

## 4. move 与 goto

### 4.1 move 算法

```text
move(I, X):
    结果 = 空集合

    对 I 中每个 item:
        如果 A -> α . X β
            加入 A -> α X . β

    返回结果
```

注意：

- 这里只处理点后面**正好是 `X`** 的 item；
- 如果点已经在末尾，不能 move；
- 如果点后面不是 `X`，也不能 move。

### 4.2 goto 算法

```text
goto(I, X):
    return closure(move(I, X))
```

也可以展开写成：

```text
goto(I, X):
    moved = move(I, X)
    return closure(moved)
```

如果 `moved` 是空集合，那么 `goto(I, X)` 也是空集合，说明状态 `I` 在符号 `X` 上没有转移。

---

## 5. LR(0) 状态构造算法

LR(0) 状态构造可以理解成：

> 从初始状态 `I0` 出发，通过 `goto` 扩展所有可达状态的 BFS。

### 5.1 初始状态

给定增强文法：

```text
E' -> E
```

其中 `E'` 是增强开始符号，`E` 是原开始符号。

初始 item 是：

```text
E' -> . E
```

初始状态为：

```text
I0 = closure({ E' -> . E })
```

核心思想是：

```text
从“接受规则”的开始 item 出发。
```

---

### 5.2 BFS 构造算法

```text
I0 = closure({ E' -> . E })

states = [I0]
state_id = { I0: 0 }
queue = [I0]

while queue 不为空:
    I = queue.pop_front()

    symbols = 收集 I 中所有 item 点后面的符号 X
              // 注意：这里是集合，重复的 X 只处理一次

    对每个 X in symbols:
        J = goto(I, X)
        // 等价于 J = closure(move(I, X))

        如果 J 是空集合:
            继续

        记录转移:
            I --X--> J

        如果 J 不在 state_id 中:
            state_id[J] = len(states)
            states.append(J)
            queue.push_back(J)
```

---

## 6. 为什么要两个 closure

LR(0) 构造中有两处 closure。

### 6.1 初始 closure

```text
I0 = closure({ E' -> . E })
```

因为一开始只有：

```text
E' -> . E
```

点后面是开始符号 `E`。

由于 `E` 是非终结符，必须展开 `E` 的产生式。

---

### 6.2 goto 里的 closure

```text
J = goto(I, X) = closure(move(I, X))
```

`move(I, X)` 只是把点越过 `X`。

如果移动之后点后面又出现了非终结符，就必须继续展开。

例如：

```text
I1:
    E' -> E .
    E  -> E . + T
```

从 `I1` 对 `+` 做 goto：

第一步，move：

```text
E -> E . + T
```

变成：

```text
E -> E + . T
```

第二步，closure：

```text
E -> E + . T
```

点后面是 `T`，而 `T` 是非终结符。

若有规则：

```text
T -> INT
```

则加入：

```text
T -> . INT
```

所以：

```text
goto(I1, +)
=
{
    E -> E + . T,
    T -> . INT
}
```

这就是状态 `I4`。

---

## 7. 完整例子

使用文法：

```text
0: E' -> E
1: E  -> E + T
2: E  -> T
3: T  -> INT
```

其中 `E'` 是增强开始符号，`E` 是原开始符号。

### 7.1 I0

```text
I0 = closure({ E' -> . E })
```

因为 `E` 是非终结符，展开 `E`：

```text
E' -> . E
E  -> . E + T
E  -> . T
```

`E -> . T` 点后面是 `T`，继续展开：

```text
T -> . INT
```

所以：

```text
I0:
    E' -> . E
    E  -> . E + T
    E  -> . T
    T  -> . INT
```

---

### 7.2 从 I0 出发

I0 中点后面的符号有：

```text
E
T
INT
```

分别做 goto：

```text
goto(I0, E)   = I1
goto(I0, T)   = I2
goto(I0, INT) = I3
```

---

### 7.3 I1

```text
I1:
    E' -> E .
    E  -> E . + T
```

含义：

- `E' -> E .`：整个输入识别完成，可以 accept；
- `E -> E . + T`：如果后面还有 `+`，可以继续 shift。

从 I1 对 `+` 做 goto：

```text
move(I1, +):
    E -> E + . T
```

点后面是 `T`，展开：

```text
T -> . INT
```

得到：

```text
I4:
    E -> E + . T
    T -> . INT
```

---

### 7.4 I2 与 I3

```text
I2:
    E -> T .
```

```text
I3:
    T -> INT .
```

它们都是完整 item，是 reduce 候选。

注意：

```text
LR(0) 只知道可以 reduce，
但不知道在什么 lookahead 下 reduce。
```

lookahead 由 SLR / LALR / LR(1) 决定。

---

### 7.5 I4

```text
I4:
    E -> E + . T
    T -> . INT
```

从 I4：

```text
goto(I4, T)   = I5
goto(I4, INT) = I3
```

其中：

```text
I5:
    E -> E + T .
```

`I3` 已经存在，所以复用，不新建状态。

---

### 7.6 最终状态图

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

---

## 8. BFS 视角下的构造顺序

按 BFS 队列：

```text
queue = [I0]
```

处理 I0：

```text
goto(I0, E)   = I1
goto(I0, T)   = I2
goto(I0, INT) = I3

queue = [I1, I2, I3]
```

处理 I1：

```text
goto(I1, +) = I4

queue = [I2, I3, I4]
```

处理 I2：无转移。

处理 I3：无转移。

处理 I4：

```text
goto(I4, T)   = I5
goto(I4, INT) = I3  // 已存在，复用

queue = [I5]
```

处理 I5：无转移。

结束。

---

## 9. 构造期 goto 与运行时动作

构造 LR(0) 状态时，统一写：

```text
goto(I, X)
```

但运行时要区分 `X` 的类型：

| 构造期转移 | 符号类型 | 运行时动作 |
|---|---|---|
| `I --终结符--> J` | terminal | `shift` |
| `I --非终结符--> J` | nonterminal | `goto` |

例如：

```text
I0 --INT--> I3
```

运行时是：

```text
shift INT，进入 I3
```

而：

```text
I0 --E--> I1
```

运行时不是读输入，而是在 reduce 后做：

```text
goto(I0, E) = I1
```

---

## 10. state identity：状态怎么判断相同

理论上，状态就是 item 集合。

所以判断两个状态是否相同，可以比较完整 item 集合：

```text
J1 == J2 当且仅当 J1 和 J2 包含相同 item
```

工程实现中常常只保存 kernel item，因为 closure 可以由 kernel 唯一推出。

所以实现里可能比较：

```text
kernel(J1) == kernel(J2)
```

但在理解算法时可以先统一认为：

```text
状态 = 完整 closure item 集合
```

---

## 11. LR(0) 的局限

LR(0) 状态图可以告诉我们：

- 哪些状态有 shift；
- 哪些状态有 goto；
- 哪些 item 完整，可以 reduce 候选；
- 哪个状态可以 accept。

但 LR(0) 不知道精确的 reduce lookahead。

例如：

```text
I3:
    T -> INT .
```

LR(0) 只能说：

```text
T -> INT 已经完整，可以 reduce
```

但它不知道：

```text
only when lookahead ∈ ???
```

所以后续需要：

| 算法 | reduce 判断方式 |
|---|---|
| LR(0) | 点到底就 reduce 候选，lookahead 不精确 |
| SLR(1) | 用 `FOLLOW(A)` |
| LR(1) | 每个 item 自带 lookahead |
| LALR(1) | 合并相同 LR(0) 核心，传播 lookahead |

这也是从 LR(0) 走到 LALR 的动机。

---

## 12. 与 TiDB / modernc.org/y 的对应关系

在 `modernc.org/y` 中：

| 概念 | 对应实现 |
|---|---|
| item | `item` |
| item 集合 | `itemSet` |
| closure | `itemSet.closure` |
| goto | `itemSet.goTo` |
| 状态去重 | `y.id` / `itemSets` |
| LR(0) 自动机 | `y.states0` |
| shift / goto 转移 | `states0` 里的 `state.actions` / `state.gotos` |
| reduce 填充 | `y.reductions` |
| lookahead 传播 | `y.lookaheads` |

所以 LR(0) 状态构造是 LALR 的前半段：

```text
states0：造 LR(0) 骨架，确定 shift/goto
lookaheads：传播 lookahead
reductions：根据 lookahead 填 reduce
conflicts：处理冲突和 default reduce
```

---

## 13. 当前阶段学习标准

给定文法：

```text
E' -> E
E  -> E + T
E  -> T
T  -> INT
```

如果你能独立完成：

1. 写出 `I0 = closure({E' -> .E})`；
2. 从 `I0` 算出 `I1/I2/I3`；
3. 从 `I1` 算出 `I4`；
4. 从 `I4` 算出 `I5`，并知道 `I3` 可复用；
5. 解释为什么终结符边是 shift，非终结符边是 goto；
6. 解释为什么 LR(0) 还不知道精确 reduce 时机；

就说明 LR(0) 状态构造已经掌握了。

下一步再进入：

```text
lookahead 传播 → SLR → LR(1) → LALR
```
