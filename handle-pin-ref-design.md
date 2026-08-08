# CycloneDDS 句柄系统:pin 与 ref 双计数器设计

本文档系统讲解 CycloneDDS 实体句柄系统中 **pin count** 与 **reference count** 双计数器的设计原理、并发保护机制,以及为什么二者必须分离。

---

## 一、设计总览

CycloneDDS 的 DDS 层实体(participant、reader、writer 等)通过一个全局句柄服务器(handleserver)管理生命周期。每个实体在句柄表中注册一个 `dds_handle_link`,其中用一个原子的 `cnt_flags` 字段同时编码两类计数:

| 计数器 | 语义 | 类比 |
|---|---|---|
| **ref count** (`HDL_REFCOUNT_MASK`) | **所有权 / 生命周期** — "我希望它继续存在" | `shared_ptr` 的引用计数 |
| **pin count** (`HDL_PINCOUNT_MASK`) | **在用 / 并发访问** — "我正在碰它,别回收" | 读写锁的读端持有 |

二者**完全独立**,可以分别增减。核心设计原则是:

> **ref 管生死,pin 管安全。把"所有权移交"和"在用者清场"解耦成两个独立阶段。**

---

## 二、cnt_flags 的位编码

[dds__handles.h:65-95](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds__handles.h#L65-L95) 把多个字段压进一个 `uintptr_t`,用不同的位段表示:

```c
/* 64-bit 布局 */
#define HDL_FLAG_CLOSING         UINT64_C(0x8000000000000000)  /* 正在关闭 */
#define HDL_FLAG_DELETE_DEFERRED UINT64_C(0x4000000000000000)  /* 删除被推迟 */
#define HDL_FLAG_PENDING         UINT64_C(0x2000000000000000)  /* 初始化中,未对外可见 */
#define HDL_FLAG_IMPLICIT        UINT64_C(0x1000000000000000)  /* 隐式创建(无独立所有权) */
#define HDL_FLAG_ALLOW_CHILDREN  UINT64_C(0x0800000000000000)  /* refc 计入子实体 */
#define HDL_FLAG_NO_USER_ACCESS  UINT64_C(0x0400000000000000)  /* 用户不可访问 */

#define HDL_REFCOUNT_MASK  UINT64_C(0x0003ffffff000000)  /* 引用计数控位 */
#define HDL_REFCOUNT_UNIT  UINT64_C(0x0000000001000000)  /* ref 的单位步长 */
#define HDL_PINCOUNT_MASK  UINT64_C(0x0000000000ffffff)  /* pin 计数控位 */
```

设计要点:

1. **ref 和 pin 分占不同的位段**,互不干扰,可以原子地同时修改各自部分。
2. **标志位独立于计数位**:`CLOSING`、`PENDING` 等是状态标志,用最高几位表示。
3. [dds__handles.h:65-66](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds__handles.h#L65-L66) 注释点明设计意图:
   > *Closing & closed can be combined, but having two gives a means for enforcing that close() be called first, then close_wait(), and then delete().*

---

## 三、ref count:所有权与生命周期

### 3.1 语义

ref count 回答的是 **"谁在持有这个实体,能不能回收"**。这是**所有权语义**,与线程数无关——单线程同样需要。

### 3.2 使用场景

#### 场景 1:父子结构所有权(不加 pin)

[dds_entity.c:308-316](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L308-L316) 子实体注册时给父实体加 ref:

```c
void dds_entity_register_child (dds_entity *parent, dds_entity *child)
{
    ddsrt_avl_insert (&dds_entity_children_td, &parent->m_children, child);
    dds_entity_add_ref_locked (parent);   // ← 只加 ref,不加 pin
}
```

含义:participant 存活时,它持有的 domain 不能被回收。此刻**没有人在访问父实体**,所以不需要 pin。如果这里也 pin,父实体就永远删不掉。

#### 场景 2:应用句柄持有

用户调用 `dds_create_reader` 拿到 `dds_entity_t` 句柄,内部对应一个 ref,表示"应用拥有这个 reader"。`dds_delete` 时 drop 这个 ref。

#### 场景 3:临时引用的借还(dds_init 模式)

这是 CycloneDDS 中反复出现的"借了就要还"模式:初始化时借出的临时 pin + ref,在永久引用(父子关系)建立后必须归还,否则会造成引用计数泄漏。以 `create_participant` 创建 participant 时对 `dds_global` 的借还为例,完整跟踪 pin 和 ref 的轨迹。

##### 借出阶段:`dds_init` 内部

[dds_init.c:130-134](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_init.c#L130-L134) 同时动了 pin 和 ref:

| 行 | 操作 | pin | ref | 说明 |
|---|---|---|---|---|
| L130 `dds_entity_init(...)` | `dds_handle_register_special` 创建句柄 | 1 | 1 | 实体自身的"存在引用",永久持有;同时带 1 个初始 pin 和 PENDING 标志 |
| L132 `dds_handle_repin(...)` | pin+1 | **2** | 1 | 给调用者借出的 pin |
| L133 `dds_entity_add_ref_locked(...)` | ref+1 | 2 | **2** | 给调用者借出的 ref |
| L134 `dds_entity_init_complete(...)` | `dds_handle_unpend` → 清 PENDING + `unpin` | **1** | 2 | 归还 L130 创建时的初始 pin(那是初始化期临时用的) |

`dds_init()` 返回时,`dds_global.m_entity` 的状态是:

- **pin = 1** ← L132 借给调用者的那个
- **ref = 2** ← L130 的永久 ref(1) + L133 借给调用者的 ref(1)

调用者(`create_participant_flags_guid`)现在欠 `dds_global` **1 个 pin + 1 个 ref**。

##### 归还阶段:`create_participant_flags_guid` 内部

L107 调用 `dds_init()` 拿到借据后,函数末尾 [dds_participant.c:168](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_participant.c#L168) 一次性归还:

```c
dds_entity_unpin_and_drop_ref (&dds_global.m_entity);   // L168
```

这一行内部做了什么?先看实体层 [dds_entity.c:137-145](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L137-L145):

```c
void dds_entity_unpin_and_drop_ref (dds_entity *e)
{
    if (dds_handle_unpin_and_drop_ref (&e->m_hdllink))   // ← 关键
    {
        dds_return_t ret = dds_delete_impl(e->m_hdllink.hdl, DIS_EXPLICIT);
        ...
    }
}
```

再看最底层的句柄层 [dds_handle_unpin_and_drop_ref](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L484-L500):

```c
bool dds_handle_unpin_and_drop_ref (struct dds_handle_link *link)
{
    ...
    new = old - HDL_REFCOUNT_UNIT - 1u;              // L491 ← ref-1 且 pin-1,一步到位
    ...
    return ((new & HDL_REFCOUNT_MASK) == 0);         // ref 归零才返回 true
}
```

第 491 行 `new = old - HDL_REFCOUNT_UNIT - 1u` 是核心:

- `HDL_REFCOUNT_UNIT` 减掉 L133 借出的那个 ref
- `- 1u` 减掉 L132 借出的那个 pin

##### 归还后的状态

L168 执行后 `dds_global.m_entity`:

- **pin = 0**(L132 的还掉了)
- **ref = 1**(只剩 L130 创建时的永久 ref)

因为 `ref != 0`,`dds_handle_unpin_and_drop_ref` 返回 `false`,所以 [dds_entity.c:141](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L141) 的 `dds_delete_impl` **不会被调用**,实体继续存活。

这个永久 ref(ref=1)会一直保留到 `dds_fini`([dds_init.c:153](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_init.c#L153))在最后销毁整个 CycloneDDS 实例时通过 `dds_entity_final_deinit_before_free` 释放。

##### 对称性总结

```
借出 (dds_init, L132+L133):     pin +1,  ref +1
归还 (dds_participant, L168):   pin -1,  ref -1   ← 同一行,同一个函数
```

`unpin_and_drop_ref` 这个名字就是把两步合并:既不是只 `unpin`,也不是只 `drop_ref`,而是**同时**还掉借的 pin 和借的 ref。这就是为什么 L168 一行就能精确归还 L132 + L133 借出的两样东西。

> **为什么必须归还?** 若不归还,domain / `dds_global` 的临时引用永远占着 ref,即使所有 participant 都被删除,这些父实体也无法释放 → 内存泄漏。此时 domain 已经通过父子关系([dds_entity_register_child](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L308-L316))被 participant **永久持有**,不再依赖借的临时引用,所以临时引用可以安全释放。

##### 错误路径的对称性

[dds_participant.c:176-178](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_participant.c#L176-L178) 的 err 分支也做同样归还:

```c
err_domain_create:
    dds_entity_unpin_and_drop_ref (&dds_global.m_entity);
err_dds_init:
    return ret;
```

保证无论成功还是失败,借的 pin + ref 都会归还——这是 CycloneDDS 严格遵守的引用计数契约。

---

## 四、pin count:并发访问保护

### 4.1 语义

pin count 回答的是 **"有没有人正在访问,此刻能不能回收"**。这是**并发保护语义**——保证在多线程(或回调重入)访问实体期间,实体不会被 free。

### 4.2 使用场景

#### 场景 1:API 调用的临时保护

所有 DDS API(`dds_write`、`dds_read`、`dds_set_qos`…)入口都先 pin 住实体,操作完 unpin。以 `dds_read` 为例 — [dds_read.c:123-143](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_read.c#L123-L143):

```c
// dds_read_impl_setup:进门领票
if ((ret = dds_entity_pin (reader_or_condition, pentity)) < 0) {
    return ret;
}
... // 执行读操作,期间实体不会被 free
// 出门退票(在 dds_read_impl_teardown 中)
dds_entity_unpin (e);
```

整个过程 **ref 不变,只动 pin**。这是 pin 最典型的用法:短寿命、per-operation 的并发保护。

#### 场景 2:持 pin 期间可能阻塞

某些 API 在持 pin 期间会阻塞(例如在条件变量上等待事件)。此时线程虽然睡眠,但**手里攥着 pin**,要叫醒它需要 delete 流程主动 broadcast(见第六节的 interrupt 步骤)。这类"阻塞访问者"的存在,正是第八节死锁论证的关键前提。

### 4.3 注意:回调期间并不持 DDS 层 pin

一个容易误解的点:listener 回调(如 `on_data_available`)被调用时,recv 线程传的是**裸指针** `rd`,**没有走 `dds_handle_pin`**。回调期间实体的存活靠的是:

- **DDSI 层的 refcount**(网络实体层面的引用)
- **`m_cb_pending_count` 计数器**([dds_reader.c:129-140](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_reader.c#L129-L140)),delete 会等待它归零

所以 DDS 层的 pin/ref 并不介入回调保护。这点在第八节的死锁论证中很重要。

---

## 五、pin 防并发的四件套

pin 防并发的核心是 **"先领票再进门,出门退票;要关门的人必须等所有持票者出来才能锁门"**。由四个机制配合完成:

### 5.1 进门:CAS 原子加 pin

[dds_handles.c:234-249](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L234-L249) 的 `dds_handle_pin_int`:

```c
do {
    cf = ddsrt_atomic_ldptr (&(*link)->cnt_flags);              // L235 原子读
    if (cf & (HDL_FLAG_CLOSING | HDL_FLAG_PENDING | ...))       // L236 先检查门在不在关
    {
        if (cf & (HDL_FLAG_CLOSING | HDL_FLAG_PENDING))
        {
            rc = DDS_RETCODE_BAD_PARAMETER;                      // 关门中,不让进
            break;
        }
        ...
    }
} while (!ddsrt_atomic_casptr (&(*link)->cnt_flags, cf, cf + delta));  // L249 CAS 原子加 pin
```

- **原子读 + CAS 写**构成完整的 RMW,保证"检查 CLOSING + 加 pin"原子不可分割。
- 若在检查和 CAS 之间被别的线程改了 flags(比如 delete 设了 CLOSING),CAS 失败,循环重来。
- CAS 成功后 `pincount += 1`,访问权被登记。

### 5.2 关门:CLOSING 拦截新 pin

调用 `dds_delete` → [dds_handle_pin_for_delete](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L265-L387) 通过 CAS 设上 `HDL_FLAG_CLOSING`:

```c
// L336 典型路径:ref 扣掉,同时设 CLOSING,pin 还加 1
cf1 = (cf - HDL_REFCOUNT_UNIT + 1u) | HDL_FLAG_CLOSING;
```

CLOSING 一旦生效,[dds_handles.c:236-242](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L236-L242) 的 `dds_handle_pin_int` 会立刻拒绝新的 pin 请求,返回 `BAD_PARAMETER`。**从此刻起新访客进不来,pincount 只会下降不会上升。**

`dds_handle_pin_for_delete` 自身 [L298](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L298) 也会检查 CLOSING,拦截重复删除:

```c
else if (cf & (HDL_FLAG_CLOSING | HDL_FLAG_PENDING))   // L298
{
    rc = DDS_RETCODE_BAD_PARAMETER;                      // 已经有人在删,拒绝
    break;
}
```

两个拦截点的分工:

| 检查点 | 拦截对象 | 效果 |
|---|---|---|
| [L236](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L236) `pin_int` | 正常 API 调用 | CLOSING 后新操作全部返回 `BAD_PARAMETER`,pincount 不再增长 |
| [L298](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L298) `pin_for_delete` | 第二个 `dds_delete` | 重复删除返回 `BAD_PARAMETER`,防双重删除 |

### 5.3 出门:原子减 pin + 广播

访客用完实体,调用 [dds_handle_unpin](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L445-L460):

```c
ddsrt_mutex_lock (&handles.lock);
if ((ddsrt_atomic_decptr_nv (&link->cnt_flags) & (HDL_FLAG_CLOSING | HDL_PINCOUNT_MASK))
    == (HDL_FLAG_CLOSING | 1u))                                 // L455
{
    ddsrt_cond_broadcast (&handles.cond);                       // L457 叫醒 delete
}
ddsrt_mutex_unlock (&handles.lock);
```

核心逻辑 L455:`ddsrt_atomic_decptr_nv` 原子减 1 并返回新值,检查是否满足 `CLOSING 且 pincount==1`。如果是 → **我是最后一个出来的**,且门关着 → `cond_broadcast` 唤醒在 `close_wait` 里等的 delete 线程。

多线程同时 unpin 时,只有让 pincount 变成 1 的那次会触发广播,避免冗余唤醒。

### 5.4 等待:close_wait 睡眠

[dds_handles.c:508-520](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L508-L520):

```c
ddsrt_mutex_lock (&handles.lock);
while ((ddsrt_atomic_ldptr (&link->cnt_flags) & HDL_PINCOUNT_MASK) != 1u)
    ddsrt_cond_wait (&handles.cond, &handles.lock);             // 睡眠等待,不占 CPU
ddsrt_mutex_unlock (&handles.lock);
```

- 等 `pincount == 1`:因为 delete 线程在 pin_for_delete 时给自己加了 1 个 pin,pincount=1 意味着**除了 delete 自己,没人在持有了**。
- `cond_wait` 让 delete 睡眠,被 5.3 的 broadcast 唤醒后重新检查(while 防虚假唤醒)。

---

## 六、删除状态机

完整的删除流程依赖 pin/ref 的分离,分三个阶段:

```
               ref>0           ref==0,pin>1         pin==1
  活跃 ──────────► CLOSING ──────────────► CLOSING ───────► 可删除
  (正常)         (pin_for_delete          (close_wait       (close,
                  设标志,drop ref,        阻塞等)            delete)
                  拒绝新 pin)
```

[dds_entity.c:448-490](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L448-L490) 的 `really_delete_pinned_closed_locked` 是核心:

```c
dds_entity_deriver_interrupt (e);              // L462 ① 叫醒阻塞的访问者
ddsrt_mutex_unlock (&e->m_mutex);

ddsrt_mutex_lock (&e->m_observers_lock);
while (e->m_cb_pending_count > 0)              // L469 ② 等回调结束
    ddsrt_cond_wait (&e->m_observers_cond, &e->m_observers_lock);
dds_reset_listener (&e->m_listener);            // L471 ③ 重置 listener,阻止新回调
ddsrt_mutex_unlock (&e->m_observers_lock);

dds_handle_close_wait (&e->m_hdllink);         // L475 ④ 等 pin 清空
dds_entity_deriver_close (e);                   // ⑤ 派生 close
dds_entity_observers_signal_delete (e);         // ⑥ 通知观察者
```

**注意 L462(interrupt)在 L475(close_wait)之前** —— 这个顺序是第八节死锁论证的关键。

### 6.1 DELETE_DEFERRED:ref 先于 pin 归零

[dds_handles.c:305-321](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L305-L321) 处理"ref 已归零但还有人 pin"的情况:

```c
else if (cf & HDL_FLAG_DELETE_DEFERRED)
{
    if (cf & HDL_REFCOUNT_MASK)
    {
        rc = DDS_RETCODE_ALREADY_DELETED;       // 还有引用,报已删
        break;
    }
    else
    {
        /* Refcount reached zero. Pin to allow deletion. */
        cf1 = (cf + 1u) | HDL_FLAG_CLOSING;     // ref 归零了,pin 一下允许删
    }
}
```

`DELETE_DEFERRED` 标记"删除已发起但被推迟",等最后一个 unpin 时触发真正的删除。

---

## 七、三种保护机制的分工

CycloneDDS 实体在并发场景下其实有**三层独立的保护机制**,各管一摊:

| 机制 | 编码位置 | 保护对象 | 典型场景 |
|---|---|---|---|
| **ref count** | `cnt_flags` 高位段 | 所有权 / 生命周期 | 父子关系、应用句柄 |
| **pin count** | `cnt_flags` 低位段 | 在用 / 并发访问 | API 调用期间的内存安全 |
| **m_cb_pending_count** | `dds_entity` 独立字段 | 回调在途 | listener 回调执行期间 |
| **DDSI 层 refcount** | DDSI 实体独立 | 网络实体存活 | recv 线程处理数据时 |

**核心原则:用不同的计数器管不同的事,让它们互不干扰。** 合并任何两个都会在某种并发或重入场景下死锁。

---

## 八、为什么必须 pin ≠ ref:死锁论证

这是整个设计最核心的问题。**从 delete 流程本身的结构出发,给出严格的代码级证明。**

### 8.1 关键前提:delete 流程的两阶段顺序

[dds_entity.c:448-490](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L448-L490) 的 `really_delete_pinned_closed_locked` 中,有两个步骤的**顺序固定**:

```c
dds_entity_deriver_interrupt (e);              // L462 ① 叫醒阻塞在实体上的访问者
...
dds_handle_close_wait (&e->m_hdllink);         // L475 ② 等所有持 pin 者退出
```

- **步骤 ① interrupt**:调用实体类型的 deriver `interrupt` 函数,广播条件变量,唤醒可能阻塞在该实体上的访问者(那些持着 pin 睡在 `cond_wait` 上的线程)。
- **步骤 ② close_wait**:等 `pincount == 1`,即所有访问者都已 unpin 退出。

**这个顺序(① 在 ② 之前)是死锁论证的核心。** 它要求 delete 能在"还有访问者持有计数"时,先执行 interrupt,再等计数清空。

### 8.2 分离设计(实际代码):无死锁

设定:线程 A 持 pin 阻塞在实体的条件变量上(睡眠等待事件),线程 B 调用 `dds_delete`。

**线程 A**(某个阻塞型 API):
```
dds_entity_pin(e)                → pincount = 2   (句柄自身1 + A的1)
                                  refcount 不变   (仍=1,只有句柄所有权)
cond_wait(...)                    ← A 睡在这里,攥的是 pin,不是 ref
```

**线程 B** — `dds_delete` → [pin_for_delete](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L265-L387):

```
drop_ref(e)                      → refcount = 0   ✅ 所有权完全移交给 delete
set CLOSING
pin += 1                         → pincount = 3   (句柄1 + A的1 + delete自己的1)
```

**关键**:ref 已归零,delete **立刻**可以进入 teardown,不必等 A 释放 pin。

继续 [dds_entity.c:462-475](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L462-L475):

```
dds_entity_deriver_interrupt(e);                     // L462 ①
    → 广播条件变量 → 叫醒 A ✅

[A 醒来]
    检测到 CLOSING → 退出等待循环
    unpin(e)                                          → pincount 下降

dds_handle_close_wait(&e->m_hdllink);                // L475 ②
    等 pincount == 1 ... A unpin 后继续下降
    最终 pincount == 1(delete 自留) → 满足
    → 安全 free
```

**没有死锁**:A 被 interrupt 叫醒,自然 unpin,close_wait 等到 pincount 归 1 后安全回收。

### 8.3 假设用 ref 兼任 pin:鸡生蛋死锁

如果只有一个 refcount 同时承担"所有权"和"在用保护"两个职责:

**线程 A**:
```
add_ref(e)                        → refcount = 2   (句柄1 + A的1)
cond_wait(...)                    ← A 睡着,攥的是 ref
```

**线程 B** `dds_delete`:
```
drop_ref(e)                       → refcount = 1   (只剩 A 的)
set CLOSING
现在要等 refcount == 0 才能 free
但 refcount = 1,A 还攥着 ❗
```

要叫醒 A,得跑 `interrupt`(步骤 ①)。但在 ref-as-pin 模型里:

- "安全的 teardown"(包括 interrupt)必须在 refcount 归零后才能进行 —— 否则就是在还有人持有引用时动实体内部状态,正是 ref 想避免的
- 可 refcount 归零**需要 A 先释放**
- A 释放**需要先被叫醒**
- 叫醒**需要跑 interrupt**
- interrupt **需要 refcount 归零**

**鸡生蛋蛋生鸡**:B 永远卡在等 refcount,A 永远睡在 cond_wait。**死锁。**

### 8.4 死锁的根因

死锁的本质是 **两个阶段被强行合并**:

1. **所有权移交阶段**:drop ref,设 CLOSING,开始 teardown(含 interrupt 叫醒阻塞者)。
2. **在用者清场阶段**:等所有持 pin 者退出,然后 free 内存。

分离设计让阶段 1 不依赖阶段 2 —— drop ref 后立刻能跑 interrupt。ref-as-pin 把两者绑成一个操作:drop ref = wait for drain,导致 teardown(含叫醒阻塞者的 interrupt)被推迟到 drain 之后,而 drain 又需要 interrupt 才能完成。

### 8.5 代码铁证:interrupt 必须在 close_wait 之前

[dds_entity.c:462](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L462) 的 `interrupt` 在 [L475](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L475) 的 `close_wait` **之前**。这个顺序只有在 ref 和 pin 分离时才可能:

- ref 已经在 pin_for_delete 里 drop 掉了(L462 之前),所以可以进入 teardown。
- pin 还没 drain(L475 才等),但 interrupt 不需要 pin drain —— 它只是 broadcast 一个条件变量。

如果 ref==pin,drop ref 就等于 wait for pin drain,L462 根本走不到。**这个顺序是两个阶段必须分离的活证据。**

---

## 九、完整并发时间线(分离设计)

线程 A(持 pin 阻塞的访问者)与线程 B(`dds_delete`)的精确竞态:

```
线程 A (阻塞型访问者)              线程 B (dds_delete)
─────────────────────              ─────────────────────
pin(e): pincount=2
cond_wait(...)
  ↓ A 睡眠
                                   pin_for_delete:
                                     CAS: drop_ref → ref=0
                                           set CLOSING
                                           pin+1 → pincount=3
                                   interrupt(e):
                                     broadcast(条件变量)
                                       ↓ 叫醒 A
被唤醒
  检测到 CLOSING → 退出等待
  unpin(e): pincount=2
    检测 CLOSING+pincount!=1
    → 不广播(还有人)
                                   close_wait:
  [A 完全返回]                       等 pincount==1...
                                       pincount 已降到 2
                                       还差一个(句柄自身的 pin)
                                     ... 最终 pincount==1
                                     → 安全 close + free
```

竞态窗口的处理:如果 A 在 B 设 CLOSING 的瞬间正在尝试 pin(但还没 CAS 成功),CAS 会失败,循环重读 flags,发现 CLOSING 已设,返回 `BAD_PARAMETER`。**不存在"读到旧值然后成功加 pin"的 TOCTOU 漏洞。**

---

## 十、常见疑问澄清

### 10.1 单线程是否需要这套机制?

**ref 单线程也需要,pin 需要视场景。**

| 场景 | ref | pin |
|---|---|---|
| 纯单线程 + 无回调 | ✅ 需要(所有权) | ❌ 几乎不需要 |
| 单线程 + 有 listener 回调 | ✅ 需要 | ✅ 需要(防重入) |
| 多线程 | ✅ 需要 | ✅ 需要(防并发) |

CycloneDDS 同时满足"有回调"和"内部多线程"两个条件:
- **内部线程**:recv 线程、GC 线程、heartbeat 线程、threadmon 等,会并发访问实体。
- **回调重入**:`dds_write` 触发 `on_publication_matched`,回调里若访问实体就是逻辑并发。

所以 pin 是必须的。即便忽略并发,pin 还兼任删除状态机的同步原语(驱动 `CLOSING → 可删除`的迁移)。

### 10.2 回调期间的真正保护是什么?

**不是 DDS 层的 pin/ref**。listener 回调被调用时:

- recv 线程传**裸指针** `rd`([dds_rhc_default.c](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_rhc_default.c) 里 `dds_reader_data_available_cb(rhc->reader)`),不走 `dds_handle_pin`。
- 保护靠 **DDSI 层 refcount**(网络实体存活)+ **`m_cb_pending_count`**([dds_reader.c:129-140](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_reader.c#L129-L140),delete 会等它归零)。

所以"回调里 add_ref 导致死锁"这个具体机制不存在。pin ≠ ref 的真正理由是第八节基于 delete 流程结构的死锁论证,不是回调。

### 10.3 为什么不直接用 ref + mutex?

- **ref + mutex 无法表达"等所有在用者退出"**:`close_wait` 靠 pincount==1 精确表达"除了 delete 自己,没人在里面"。纯 ref count 无法区分"有人在用"和"有人拥有"。
- **mutex 不能跨 cond_wait 持有**:访问者在 `cond_wait` 睡眠时会释放它持有的 mutex,但需要另一个机制(pin)保证实体在此期间不被 free。

### 10.4 `dds_entity_init_complete` 会不会销毁实体?

**不会**。[dds_entity.c:303-306](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L303-L306):

```c
void dds_entity_init_complete (dds_entity *entity)
{
    dds_handle_unpend (&entity->m_hdllink);
}
```

[dds_handle_unpend](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L176-L188) 只做两件事:

```c
ddsrt_atomic_andptr (&link->cnt_flags, ~HDL_FLAG_PENDING);  // 清 PENDING 标志
dds_handle_unpin (link);                                     // 仅递减 pin 计数
```

**没有调用 `drop_ref`,引用计数不变,实体不会被销毁。** 它的语义是"我初始化完了,对外开放了",清除构造期的 `PENDING` 保护标志。

---

## 十一、总结

### 设计哲学

> **用不同的计数器管不同的事,让它们互不干扰。**

CycloneDDS 用四个独立的计数/标志系统保护实体的不同侧面:

| 系统 | 管什么 |
|---|---|
| ref count | 所有权 —— 谁持有它,能不能回收 |
| pin count | 在用 —— 有没有人正在访问,此刻能不能 free |
| m_cb_pending_count | 回调在途 —— listener 执行期间的保护 |
| DDSI 层 refcount | 网络实体存活 —— recv 线程处理数据时的保护 |

### pin ≠ ref 的本质

把 **"所有权移交"** 和 **"在用者清场"** 解耦成两个独立阶段:

1. **drop ref** → 所有权移交,可以开始 teardown(含 interrupt 叫醒阻塞者)。
2. **wait pin drain** → 等所有在用者退出,然后 free 内存。

阶段 1 不依赖阶段 2,所以 delete 能在还有访问者持 pin 时就跑 interrupt 叫醒它们;访问者被叫醒后自然 unpin,让阶段 2 完成。如果用单一计数器合并这两个阶段,delete 既没法开始拆(要等访问者走)、访问者又走不了(要等 delete 叫醒),死锁。

### 关键代码索引

| 机制 | 位置 |
|---|---|
| 位编码定义 | [dds__handles.h:65-95](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds__handles.h#L65-L95) |
| pin 原子加 + CLOSING 拦截 | [dds_handles.c:209-253](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L209-L253) |
| pin_for_delete 设 CLOSING | [dds_handles.c:265-387](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L265-L387) |
| unpin + 广播 | [dds_handles.c:445-460](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L445-L460) |
| close_wait 睡眠 | [dds_handles.c:508-520](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_handles.c#L508-L520) |
| 删除流程(interrupt→close_wait) | [dds_entity.c:448-490](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L448-L490) |
| 父子关系加 ref | [dds_entity.c:308-316](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_entity.c#L308-L316) |
| 借还契约(dds_init) | [dds_init.c:130-134](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_init.c#L130-L134) |
| 借还契约(participant 归还) | [dds_participant.c:165-168](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_participant.c#L165-L168) |
| API 调用的 pin/unpin 示例 | [dds_read.c:123-143](file:///root/work/cyclonedds-11.0.1/src/core/ddsc/src/dds_read.c#L123-L143) |
