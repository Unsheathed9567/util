/*
 * pin_ref_template.c
 * 基于 CycloneDDS dds_handles.c / dds_entity.c 提取的 pin/ref 双计数器机制模板
 *
 * 核心设计: ref 管所有权(生死), pin 管在用(并发安全)。
 * 两者独立编码在同一个原子字 cnt_flags 的不同位段, 互不干扰。
 * 删除流程分两阶段: 先 drop ref(移交所有权, 可跑 interrupt),
 *                   再 close_wait(等 pin 清空, 可 free 内存)。
 *
 * 编译运行:
 *   gcc -std=c11 -pthread -O2 -o pin_ref_template pin_ref_template.c
 *   ./pin_ref_template
 *
 * 预期输出: 两段演示均无死锁, 线程 A 的访问安全完成后线程 B 才释放实体。
 */

#define _DEFAULT_SOURCE /* usleep */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <pthread.h>
#include <unistd.h>
#include <assert.h>
#include <string.h>
#include <time.h>
#include <stdarg.h>

/* ========================================================================
 * 第一部分: 位编码
 * 与 CycloneDDS dds__handles.h 的布局一致(简化: 省略部分标志位)
 * ========================================================================
 *
 *  cnt_flags (64-bit) 布局:
 *
 *  63            61 60        48 47              24 23               0
 *  +-----+-----+---+-----------+------------------+-------------------+
 *  |CLOS |PEND |...|  refcount |     (unused)     |    pincount       |
 *  |ING  |ING  |   |           |                  |                   |
 *  +-----+-----+---+-----------+------------------+-------------------+
 *                            ^HD REFCOUNT_UNIT     ^HD 1u
 */

#define FLAG_CLOSING (1ULL << 63) /* 正在关闭, 拒绝新 pin */
#define FLAG_PENDING (1ULL << 61) /* 初始化中, 未对外可见 */

#define REFCOUNT_UNIT (1ULL << 24)         /* ref 的步长 */
#define REFCOUNT_MASK (0x3ffffffULL << 24) /* ref 位段 */
#define PINCOUNT_MASK (0xffffffULL)        /* pin 位段 */

/* 便捷取值 */
static inline uintptr_t get_pin(uintptr_t cf) { return cf & PINCOUNT_MASK; }
static inline uintptr_t get_ref(uintptr_t cf) { return (cf & REFCOUNT_MASK) / REFCOUNT_UNIT; }

/* ========================================================================
 * 第二部分: 数据结构
 * ======================================================================== */

/* 全局协调锁 + 条件变量 (对应 CycloneDDS 的 handles.lock / handles.cond)
 * 所有涉及 cond_wait/broadcast 的操作都通过它协调, 防止丢失唤醒 */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;

/* 中断回调: delete 流程调用它叫醒阻塞在实体上的访问者 */
typedef void (*interrupt_fn)(void *entity);

/* 句柄链接 (对应 CycloneDDS 的 dds_handle_link) */
typedef struct handle_link
{
    atomic_uintptr_t cnt_flags; /* 编码 ref + pin + flags 的原子字 */
    int hdl;                    /* 句柄号 */
    void *entity;               /* 关联的实体指针 */
    interrupt_fn interrupt;     /* 实体的中断回调 */
} handle_link;

/* ========================================================================
 * 第三部分: 核心操作 (忠实对应 CycloneDDS dds_handles.c)
 * ======================================================================== */

/* ---- 3.1 创建句柄 (对应 dds_handle_create_int) ----
 * 初始: PENDING + pin=1 + ref=1
 * PENDING 阻止外部访问, 直到 unpend 清除 */
static void handle_create(handle_link *link, void *entity, interrupt_fn intr)
{
    uintptr_t flags = FLAG_PENDING | REFCOUNT_UNIT | 1u; /* PENDING, ref=1, pin=1 */
    atomic_store(&link->cnt_flags, flags);
    link->hdl = 1; /* 模板中用固定号, 真实代码用随机号 */
    link->entity = entity;
    link->interrupt = intr;
}

/* ---- 3.2 完成初始化 (对应 dds_handle_unpend) ----
 * 清除 PENDING + 归还构造期临时 pin */
static void handle_unpend(handle_link *link)
{
    /* 清 PENDING 标志 */
    uintptr_t cf = atomic_load(&link->cnt_flags);
    assert(cf & FLAG_PENDING);
    atomic_store(&link->cnt_flags, cf & ~FLAG_PENDING);

    /* 归还构造期的初始 pin (= unpin) */
    pthread_mutex_lock(&g_lock);
    uintptr_t newv = atomic_fetch_sub(&link->cnt_flags, 1) - 1; /* fetch_sub 返回旧值 */
    if ((newv & (FLAG_CLOSING | PINCOUNT_MASK)) == (FLAG_CLOSING | 1u))
        pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

/* ---- 3.3 加 pin (对应 dds_handle_pin_int) ----
 * CAS 循环: 检查 CLOSING/PENDING, 原子地 pincount+1
 * 返回 false 表示实体正在关闭或未就绪, 拒绝访问 */
static bool handle_pin(handle_link *link)
{
    uintptr_t cf;
    do
    {
        cf = atomic_load(&link->cnt_flags);
        if (cf & (FLAG_CLOSING | FLAG_PENDING))
            return false; /* 关门中 / 初始化中, 拒绝 */
    } while (!atomic_compare_exchange_strong(&link->cnt_flags, &cf, cf + 1));
    /* CAS 成功: pincount 已 +1, 本线程获得访问权 */
    return true;
}

/* ---- 3.4 减 pin (对应 dds_handle_unpin) ----
 * 原子地 pincount-1; 若是 CLOSING 状态下的最后一个人(pincount 降到 1),
 * 广播唤醒 close_wait 中的 delete 线程 */
static void handle_unpin(handle_link *link)
{
    pthread_mutex_lock(&g_lock);
    /* atomic_fetch_sub 返回旧值, 新值 = 旧值 - 1 */
    uintptr_t newv = atomic_fetch_sub(&link->cnt_flags, 1) - 1;
    if ((newv & (FLAG_CLOSING | PINCOUNT_MASK)) == (FLAG_CLOSING | 1u))
        pthread_cond_broadcast(&g_cond); /* 叫醒 delete 线程 */
    pthread_mutex_unlock(&g_lock);
}

/* ---- 3.5 加 ref (对应 dds_handle_add_ref) ----
 * 纯原子操作, 不需要 mutex (无 cond 协调) */
static void handle_add_ref(handle_link *link)
{
    atomic_fetch_add(&link->cnt_flags, REFCOUNT_UNIT);
}

/* ---- 3.6 减 ref (对应 dds_handle_drop_ref) ----
 * 无条件操作: 直接原子减, 无需 CAS
 * (CycloneDDS 原始代码用 CAS, 但操作无条件, 原子减等价且更高效)
 * 返回 true 表示 ref 归零, 调用方应触发删除
 * 用途: 子实体删除时给父实体 drop ref (父的 ref 由 register_child 加的) */
__attribute__((unused)) static bool handle_drop_ref(handle_link *link)
{
    /* atomic_fetch_sub 返回旧值, 新值 = 旧值 - REFCOUNT_UNIT */
    uintptr_t newv = atomic_fetch_sub(&link->cnt_flags, REFCOUNT_UNIT) - REFCOUNT_UNIT;

    pthread_mutex_lock(&g_lock);
    if ((newv & (FLAG_CLOSING | PINCOUNT_MASK)) == (FLAG_CLOSING | 1u))
        pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    return (newv & REFCOUNT_MASK) == 0; /* ref 归零? */
}

/* ---- 3.7 同时减 pin + 减 ref (对应 dds_handle_unpin_and_drop_ref) ----
 * 无条件操作: 直接原子减, 无需 CAS
 * (CycloneDDS 原始代码用 CAS, 但操作无条件, 原子减等价且更高效)
 * 返回 true 表示 ref 归零, 调用方应触发删除 */
static bool handle_unpin_and_drop_ref(handle_link *link)
{
    /* atomic_fetch_sub 返回旧值, 新值 = 旧值 - (REFCOUNT_UNIT + 1) */
    uintptr_t newv = atomic_fetch_sub(&link->cnt_flags, REFCOUNT_UNIT + 1u) - (REFCOUNT_UNIT + 1u);

    pthread_mutex_lock(&g_lock);
    if ((newv & (FLAG_CLOSING | PINCOUNT_MASK)) == (FLAG_CLOSING | 1u))
        pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    return (newv & REFCOUNT_MASK) == 0; /* ref 归零? */
}

/* ---- 3.8 为删除而 pin (对应 dds_handle_pin_for_delete) ----
 * CAS 循环: 检查是否已在关闭; 原子地 drop ref + set CLOSING + pin+1
 * 返回 true 表示成功取得删除权 */
static bool handle_pin_for_delete(handle_link *link)
{
    uintptr_t cf, cf1;
    do
    {
        cf = atomic_load(&link->cnt_flags);
        if (cf & (FLAG_CLOSING | FLAG_PENDING))
            return false; /* 已经有人在删了 */
        /* drop ref + set CLOSING + pin+1 (delete 线程自留一个 pin) */
        cf1 = (cf - REFCOUNT_UNIT + 1u) | FLAG_CLOSING;
    } while (!atomic_compare_exchange_strong(&link->cnt_flags, &cf, cf1));
    /* CAS 成功: CLOSING 已生效, 新 pin 被拒, ref 已移交 */
    return true;
}

/* ---- 3.9 等待所有 pin 清空 (对应 dds_handle_close_wait) ----
 * 阻塞直到 pincount == 1 (只剩 delete 线程自己的 pin) */
static void handle_close_wait(handle_link *link)
{
    pthread_mutex_lock(&g_lock);
    while ((atomic_load(&link->cnt_flags) & PINCOUNT_MASK) != 1u)
        pthread_cond_wait(&g_cond, &g_lock); /* 睡眠等待, 被 unpin 广播唤醒 */
    pthread_mutex_unlock(&g_lock);
}

/* ---- 3.10 从句柄表移除 (对应 dds_handle_delete) ---- */
static void handle_delete(handle_link *link)
{
    /* 模板中仅断言状态; 真实代码从全局哈希表移除 */
    uintptr_t cf = atomic_load(&link->cnt_flags);
    assert(cf & FLAG_CLOSING);
    assert(get_ref(cf) == 0);
    assert(get_pin(cf) == 1);
    /* 此处可 free 实体内存 */
}

/* ========================================================================
 * 第四部分: 完整删除流程 (对应 dds_entity.c really_delete_pinned_closed_locked)
 * ========================================================================
 *
 * 关键顺序: interrupt 在 close_wait 之前
 *   ① pin_for_delete: drop ref, set CLOSING
 *   ② interrupt:      叫醒阻塞的访问者
 *   ③ close_wait:     等所有 pin 清空
 *   ④ delete:         释放内存
 *
 * 这个顺序只有在 ref 和 pin 分离时才可能 —— 见文档第八节死锁论证。
 */

/* 打印当前 pin/ref 状态 (供 demo3 使用) */
__attribute__((unused)) static void print_state(const char *label, handle_link *link)
{
    uintptr_t cf = atomic_load(&link->cnt_flags);
    printf("    %-20s pin=%lu, ref=%lu%s\n",
           label, (unsigned long)get_pin(cf), (unsigned long)get_ref(cf),
           (cf & FLAG_CLOSING) ? "  [CLOSING]" : "");
}

/* ========================================================================
 * Timeline 输出系统: 多线程并列时间线
 * 每个 demo 运行时收集事件, 结束后按时间排序打印列式时间线
 * ======================================================================== */

#define MAX_TL_EVENTS 128
#define TL_COL_W 24

typedef struct
{
    int ms;
    int col_idx;
    char msg[TL_COL_W + 1];
} tl_event_t;

static tl_event_t g_tl_evts[MAX_TL_EVENTS];
static atomic_int g_tl_n;
static struct timespec g_tl_t0;
static const char *g_tl_cols[8];
static int g_tl_ncols;
static bool g_tl_active;

static void tl_init(const char *cols[], int ncols)
{
    g_tl_n = 0;
    g_tl_ncols = ncols;
    g_tl_active = true;
    for (int i = 0; i < ncols && i < 8; i++)
        g_tl_cols[i] = cols[i];
    clock_gettime(CLOCK_MONOTONIC, &g_tl_t0);
}

static int tl_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int)((now.tv_sec - g_tl_t0.tv_sec) * 1000 +
                 (now.tv_nsec - g_tl_t0.tv_nsec) / 1000000);
}

static int tl_col_idx(const char *col)
{
    for (int i = 0; i < g_tl_ncols; i++)
        if (strcmp(g_tl_cols[i], col) == 0)
            return i;
    return g_tl_ncols - 1;
}

/* 统一输出: timeline 激活时记日志, 否则直接 printf (demo3 用) */
static void tl_out(const char *col, const char *fmt, ...)
{
    char buf[TL_COL_W + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (!g_tl_active)
    {
        printf("  %s\n", buf);
        return;
    }
    int idx = atomic_fetch_add(&g_tl_n, 1);
    if (idx >= MAX_TL_EVENTS)
    {
        atomic_fetch_sub(&g_tl_n, 1);
        return;
    }
    g_tl_evts[idx].ms = tl_now();
    g_tl_evts[idx].col_idx = tl_col_idx(col);
    strncpy(g_tl_evts[idx].msg, buf, TL_COL_W);
    g_tl_evts[idx].msg[TL_COL_W] = '\0';
}

/* 带状态的输出 */
static void tl_out_state(const char *col, const char *action, handle_link *link)
{
    uintptr_t cf = atomic_load(&link->cnt_flags);
    tl_out(col, "%s p=%lu r=%lu%s", action,
           (unsigned long)get_pin(cf), (unsigned long)get_ref(cf),
           (cf & FLAG_CLOSING) ? " C" : "");
}

static int tl_cmp(const void *a, const void *b)
{
    const tl_event_t *ea = a, *eb = b;
    if (ea->ms != eb->ms)
        return ea->ms - eb->ms;
    return ea->col_idx - eb->col_idx;
}

static void tl_print(void)
{
    g_tl_active = false;
    qsort(g_tl_evts, g_tl_n, sizeof(tl_event_t), tl_cmp);

    /* 表头 */
    printf("  %4s", "ms");
    for (int i = 0; i < g_tl_ncols; i++)
        printf("  %-*s", TL_COL_W, g_tl_cols[i]);
    printf("\n  ----");
    for (int i = 0; i < g_tl_ncols; i++)
        printf("  %.*s", TL_COL_W, "------------------------");
    printf("\n");

    /* 事件行 */
    for (int i = 0; i < g_tl_n; i++)
    {
        tl_event_t *e = &g_tl_evts[i];
        printf("  %4d", e->ms);
        for (int j = 0; j < e->col_idx; j++)
            printf("  %-*s", TL_COL_W, "");
        printf("  %s\n", e->msg);
    }
}

/* ========================================================================
 * 第五部分: 实体 (封装完整生命周期, 匹配 create/delete)
 * ======================================================================== */

typedef struct entity
{
    handle_link link;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool closed; /* 供阻塞访问者检查 */
} entity;

/* 中断回调: 广播条件变量, 叫醒阻塞在 cond 上的访问者 */
static void entity_interrupt(void *arg)
{
    entity *e = (entity *)arg;
    pthread_mutex_lock(&e->lock);
    e->closed = true;
    pthread_cond_broadcast(&e->cond);
    pthread_mutex_unlock(&e->lock);
}

/* 创建实体: malloc + 初始化 mutex/cond + handle_create + handle_unpend
 * 返回 pin=0, ref=1 的可用实体 (对外可见) */
static entity *entity_create(void)
{
    entity *e = malloc(sizeof(entity));
    memset(e, 0, sizeof(*e));
    pthread_mutex_init(&e->lock, NULL);
    pthread_cond_init(&e->cond, NULL);
    handle_create(&e->link, e, entity_interrupt);
    handle_unpend(&e->link); /* 清 PENDING, 对外可见 */
    return e;
}

/* 删除实体: 抢删除权 → interrupt → close_wait → 释放
 * close_wait 返回后所有访问者已 unpin, 可安全释放内存 */
static void entity_delete(entity *e)
{
    /* ① 取得删除权: drop ref + set CLOSING */
    if (!handle_pin_for_delete(&e->link))
    {
        tl_out("delete", "already closing, skip");
        return;
    }
    tl_out_state("delete", "CLOSING set:", &e->link);

    /* ② 叫醒阻塞在实体上的访问者 */
    if (e->link.interrupt)
    {
        tl_out("delete", "interrupt -> wake");
        e->link.interrupt(e->link.entity);
    }

    /* ③ 等所有 pin 清空 (阻塞访问者退出后会 unpin, 唤醒这里) */
    tl_out("delete", "close_wait...");
    handle_close_wait(&e->link);
    tl_out_state("delete", "close_wait done", &e->link);

    /* ④ 释放句柄 + 销毁 mutex/cond + free */
    handle_delete(&e->link);
    tl_out("delete", "freed");
    pthread_mutex_destroy(&e->lock);
    pthread_cond_destroy(&e->cond);
    free(e);
}

/* ========================================================================
 * 第六部分: 演示 1 — 多线程并发访问 + 删除
 *
 * 3 个 worker 并发 pin → 做事(不同时长) → unpin
 * main 在 worker 还在工作时启动 delete
 * 预期: close_wait 等所有 worker unpin 后才完成, 无死锁
 * ======================================================================== */

typedef struct
{
    entity *e;
    const char *name;
    int work_ms;
} worker_arg;

static void *worker_thread(void *arg)
{
    worker_arg *wa = (worker_arg *)arg;
    entity *e = wa->e;

    if (!handle_pin(&e->link))
    {
        tl_out(wa->name, "pin FAIL (closing)");
        return NULL;
    }
    tl_out_state(wa->name, "pin aft", &e->link);
    usleep(wa->work_ms * 1000); /* 模拟工作 */
    tl_out_state(wa->name, "unpin bef", &e->link);
    handle_unpin(&e->link);
    tl_out_state(wa->name, "unpin aft", &e->link);
    return NULL;
}

static void demo1(void)
{
    printf("=== 演示 1: 多线程并发访问 + 删除 ===\n");
    entity *e = entity_create();

    const char *cols[] = {"worker-A", "worker-B", "worker-C", "delete"};
    tl_init(cols, 4);
    tl_out("delete", "create: p=0 r=1");

    /* 3 个 worker, 工作时长不同, 并发启动 */
    worker_arg args[3] = {
        {e, "worker-A", 100},
        {e, "worker-B", 200},
        {e, "worker-C", 300},
    };
    pthread_t threads[3];
    for (int i = 0; i < 3; i++)
        pthread_create(&threads[i], NULL, worker_thread, &args[i]);

    usleep(150000); /* 等 150ms: A 已做完, B/C 还在工作 */

    entity_delete(e); /* close_wait 等所有 worker unpin 后释放 */

    for (int i = 0; i < 3; i++)
        pthread_join(threads[i], NULL);
    tl_print();
    printf("\n");
}

/* ========================================================================
 * 第七部分: 演示 2 — 多线程阻塞访问者 + 删除 (死锁论证核心场景)
 *
 * 2 个 accessor 并发 pin → 阻塞在 cond_wait
 * main 启动 delete: interrupt 叫醒所有 accessor → close_wait 等所有 unpin
 *
 * 若用 ref 兼任 pin: drop ref 后要等 ref==0,
 * 但 accessor 持 ref 睡着; 要叫醒得跑 interrupt, 但 interrupt 要等 ref==0 → 死锁。
 * 分离设计: drop ref 后立刻 interrupt → accessor 醒来 unpin → close_wait 完成。
 * ======================================================================== */

typedef struct
{
    entity *e;
    const char *name;
} accessor_arg;

static void *blocked_accessor(void *arg)
{
    accessor_arg *aa = (accessor_arg *)arg;
    entity *e = aa->e;

    if (!handle_pin(&e->link))
    {
        tl_out(aa->name, "pin FAIL");
        return NULL;
    }
    tl_out_state(aa->name, "pin ok, block", &e->link);

    /* 模拟阻塞型 API: 持 pin 睡在条件变量上 */
    pthread_mutex_lock(&e->lock);
    while (!e->closed)
        pthread_cond_wait(&e->cond, &e->lock);
    pthread_mutex_unlock(&e->lock);

    tl_out_state(aa->name, "woken, unpin bef", &e->link);
    handle_unpin(&e->link);

    tl_out_state(aa->name, "woken, unpin aft", &e->link);
    return NULL;
}

static void demo2(void)
{
    printf("=== 演示 2: 多线程阻塞访问者 + 删除 (死锁论证核心场景) ===\n");
    entity *e = entity_create();

    const char *cols[] = {"accessor-A", "accessor-B", "delete"};
    tl_init(cols, 3);
    tl_out("delete", "create: p=0 r=1");

    /* 2 个 accessor 并发 pin 并阻塞 */
    accessor_arg args[2] = {
        {e, "accessor-A"},
        {e, "accessor-B"},
    };
    pthread_t threads[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&threads[i], NULL, blocked_accessor, &args[i]);

    usleep(50000); /* 等 accessor 都 pin 并阻塞 */

    entity_delete(e); /* close_wait 等所有 accessor unpin 后释放 */

    for (int i = 0; i < 2; i++)
        pthread_join(threads[i], NULL);
    tl_print();
    printf("\n");
}

/* ========================================================================
 * 第八部分: 演示 3 — 借还契约 (dds_init 模式)
 *
 * 借出: add_ref + repin (pin+1, ref+1)
 * 归还: unpin_and_drop_ref (pin-1, ref-1, 一步到位)
 * 归还后 ref 从 2 降到 1 (永久 ref), 实体继续存活
 * ======================================================================== */

static void demo3(void)
{
    printf("=== 演示 3: 借还契约 (dds_init 模式) ===\n");
    entity *e = entity_create();

    uintptr_t cf = atomic_load(&e->link.cnt_flags);
    printf("  初始状态:        pin=%lu, ref=%lu\n",
           (unsigned long)get_pin(cf), (unsigned long)get_ref(cf));

    /* 借出: pin+1, ref+1 (对应 dds_init L132+L133) */
    handle_add_ref(&e->link);                /* L133: ref+1 */
    atomic_fetch_add(&e->link.cnt_flags, 1); /* L132: repin, pin+1 */
    cf = atomic_load(&e->link.cnt_flags);
    printf("  借出后:          pin=%lu, ref=%lu  (欠 1 pin + 1 ref)\n",
           (unsigned long)get_pin(cf), (unsigned long)get_ref(cf));

    /* 归还: pin-1, ref-1 (对应 dds_participant L168 unpin_and_drop_ref) */
    bool ref_zero = handle_unpin_and_drop_ref(&e->link);
    cf = atomic_load(&e->link.cnt_flags);
    printf("  归还后:          pin=%lu, ref=%lu  (ref归零=%s)\n",
           (unsigned long)get_pin(cf), (unsigned long)get_ref(cf),
           ref_zero ? "是" : "否");

    printf("  → ref!=0, 实体继续存活 (永久 ref 还在)\n");

    /* 真正删除 */
    printf("  最终删除:\n");
    entity_delete(e);
    printf("\n");
}

/* ========================================================================
 * main
 * ======================================================================== */

int main(void)
{
    printf("CycloneDDS pin/ref 双计数器机制 — 可运行模板\n");
    printf("=============================================\n\n");

    demo1(); /* 普通并发访问 + 删除 */
    demo2(); /* 阻塞访问者 + 删除 (死锁论证) */
    demo3(); /* 借还契约 */

    printf("=============================================\n");
    printf("所有演示完成, 无死锁。\n");
    return 0;
}
