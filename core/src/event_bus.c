/**
 * @file event_bus.c
 * @author H-000-H
 * @brief event bus 实现
 * @note event_bus.c — 轻量事件通知总线
 * @note 设计约束:
 * @note - 单例, 纯 C 实现, 无全局构造函数/析构函数 (SIOF 安全)
 * @note - 订阅表仅追加不删除, 经 Acquire/Release 原子计数无锁遍历, 零大栈帧拷贝
 * @note - RTOS 下走低优先级后台任务 + 静态二值信号量安全退出; 裸机走主循环 event_bus_poll
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "event_bus.h"

#include "compiler_compat.h"
#include "config.h"
#include "hal_amp.h"
#include "mini_backend.h"
#include "system_log.h"

/* 未调用 event_bus_init() 前 bus.inited 为 false (零初始化),
 * C++ 全局构造函数若在 main() 前偷跑调用 post 会直接返回 MINI_ERR_AGAIN。 */

#define K_TAG "EventBus"

#ifdef CONFIG_EVENT_BUS_QUEUE_LEN
#define K_QUEUE_LEN CONFIG_EVENT_BUS_QUEUE_LEN
#else
#define K_QUEUE_LEN 64
#endif

#ifdef CONFIG_EVENT_BUS_MAX_SUBSCRIBERS
#define K_MAX_SUBSCRIBERS CONFIG_EVENT_BUS_MAX_SUBSCRIBERS
#else
#define K_MAX_SUBSCRIBERS 24
#endif

#if defined(CONFIG_OS_BARE)
MINI_STATIC_ASSERT((K_QUEUE_LEN > 0) && ((K_QUEUE_LEN & (K_QUEUE_LEN - 1)) == 0),
		   "CONFIG_EVENT_BUS_QUEUE_LEN must be a power of 2 on CONFIG_OS_BARE");
#else
#ifdef CONFIG_EVENT_BUS_DISPATCH_PRIO
#define K_DISPATCH_PRIO CONFIG_EVENT_BUS_DISPATCH_PRIO
#elif defined(CONFIG_OS_FREERTOS)
#define K_DISPATCH_PRIO 3
#else
#define K_DISPATCH_PRIO 20
#endif

#ifdef CONFIG_EVENT_BUS_DISPATCH_STACK
#define K_DISPATCH_STACK CONFIG_EVENT_BUS_DISPATCH_STACK
#else
#define K_DISPATCH_STACK 2048
#endif

#ifdef CONFIG_EVENT_BUS_STOP_WAIT_MS
#define K_STOP_WAIT_MS CONFIG_EVENT_BUS_STOP_WAIT_MS
#else
#define K_STOP_WAIT_MS 500
#endif
#endif /* CONFIG_OS_BARE */

/* -------------------------------------------------------------------------- */
/* 内部数据结构 */
/* -------------------------------------------------------------------------- */
struct subscriber {
	uint32_t	 id_min;    /**< 订阅起始事件 ID */
	uint32_t	 id_max;    /**< 订阅结束事件 ID */
	event_callback_t callback;  /**< 事件回调函数 */
	void		*user_data; /**< 用户私有数据 */
};

struct event_bus {
	struct subscriber subscribers[K_MAX_SUBSCRIBERS]; /**< 订阅者表 (仅追加) */
	MINI_ATOMIC_UINT  count;			  /**< 当前订阅者数量 */
	MINI_ATOMIC_BOOL  inited;			  /**< 是否已初始化 */
	MINI_ATOMIC_BOOL  running;			  /**< 是否已启动分发 */
	MINI_ATOMIC_BOOL  stopping;			  /**< 是否正在停止 */
	MINI_ATOMIC_BOOL  is_sealed;			  /**< 是否已封禁 (不再接受新订阅) */
	MINI_ATOMIC_UINT  post_inflight;		  /**< 在途入队并发计数 (防销毁竞争) */
	MINI_ATOMIC_UINT  dropped;			  /**< 丢弃事件计数 */

	mini_queue_t *queue; /**< 事件队列 */

	mini_mutex_t *sub_lock; /**< 订阅者表写锁 */
	uint8_t	      sub_lock_storage[MINI_MUTEX_STORAGE_SIZE] MINI_ALIGNED(4); /**< 锁静态存储 */

#if !defined(CONFIG_OS_BARE)
	mini_task_handle_t task;						 /**< 分派任务句柄 */
	mini_sem_t	  *exit_sem;						 /**< 退出同步信号量 */
	uint8_t exit_sem_storage[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);	 /**< 信号量静态存储 */
	mini_sem_t *inflight_sem;						 /**< 在途 post 排空信号量 */
	uint8_t inflight_sem_storage[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);	 /**< 信号量静态存储 */
#endif
};

/* -------------------------------------------------------------------------- */
/* 内部静态单例 */
/* -------------------------------------------------------------------------- */
static struct event_bus bus = { 0 };

/* -------------------------------------------------------------------------- */
/* 单条事件分派 (任务态与裸机轮询共用) */
/* -------------------------------------------------------------------------- */
/**
 * @brief 将单条事件广播给匹配的订阅者
 * @param[in] event 待分发事件指针
 * @note 订阅表仅追加不删除, 通过 Acquire 加载 count 即可安全无锁遍历已发布槽位,
 *       既避免持锁回调导致的死锁/优先级反转, 也避免大快照数组压爆任务栈。
 */
static void event_bus_dispatch_one(const struct event *event)
{
	uint32_t sub_count = MINI_ATOMIC_LOAD(&bus.count, MINI_ACQUIRE);

	for (uint32_t index = 0; index < sub_count; index++) {
		struct subscriber sub = bus.subscribers[index];
		if (sub.callback != NULL && event->id >= sub.id_min && event->id <= sub.id_max)
			sub.callback(event, sub.user_data);
	}
}

#if !defined(CONFIG_OS_BARE)
/* -------------------------------------------------------------------------- */
/* 分派任务 (静态函数, 仅 RTOS 内部使用) */
/* -------------------------------------------------------------------------- */
/**
 * @brief EventBus 后台分派任务: 阻塞等待事件队列并回调匹配订阅者
 * @param[in] param 任务入口参数 (未使用)
 * @note 纯事件驱动任务不盲喂硬件 IWDG (避免高优先级抢占喂狗掩盖业务死锁),
 *       退出前通过静态二值信号量通知 event_bus_stop()。
 */
static void event_bus_dispatch_task(void *param)
{
	MINI_UNUSED_PARAM(param);
	struct event event;

	while (!MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE) &&
	       mini_queue_receive(bus.queue, &event, MINI_WAIT_FOREVER)) {
		if (MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE))
			break;

		event_bus_dispatch_one(&event);
	}

	MT_LOG_INFO(K_TAG, "dispatch task exiting");
	if (bus.exit_sem != NULL)
		MINI_IGNORE_RESULT(mini_sem_post(bus.exit_sem));
	mini_task_self_delete();
}
#endif /* !CONFIG_OS_BARE */

/* -------------------------------------------------------------------------- */
/* 公开 API */
/* -------------------------------------------------------------------------- */

/**
 * @brief 初始化 EventBus
 * @return MINI_OK 成功; MINI_ERR_ISR 中断上下文调用; MINI_ERR_NOMEM 队列/锁/信号量创建失败
 */
mt_err_t event_bus_init(void)
{
	if (hal_is_in_isr())
		return MINI_ERR_ISR;
	if (MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE))
		return MINI_OK;

	bus.queue = mini_queue_create(K_QUEUE_LEN, sizeof(struct event));
	if (bus.queue == NULL) {
		MT_LOG_ERROR(K_TAG, "FATAL: mini_queue_create failed — event bus unusable");
		return MINI_ERR_NOMEM;
	}

	if (mini_mutex_create_static(&bus.sub_lock, bus.sub_lock_storage,
				     sizeof(bus.sub_lock_storage)) != MINI_OK ||
	    bus.sub_lock == NULL) {
		MT_LOG_ERROR(K_TAG, "FATAL: mutex create failed");
		mini_queue_delete(bus.queue);
		bus.queue = NULL;
		return MINI_ERR_NOMEM;
	}

#if !defined(CONFIG_OS_BARE)
	if (mini_sem_create_binary_static(&bus.exit_sem, bus.exit_sem_storage,
					  sizeof(bus.exit_sem_storage)) != MINI_OK ||
	    bus.exit_sem == NULL) {
		MT_LOG_ERROR(K_TAG, "FATAL: exit semaphore create failed");
		mini_mutex_destroy(bus.sub_lock);
		bus.sub_lock = NULL;
		mini_queue_delete(bus.queue);
		bus.queue = NULL;
		return MINI_ERR_NOMEM;
	}
	if (mini_sem_create_binary_static(&bus.inflight_sem, bus.inflight_sem_storage,
					  sizeof(bus.inflight_sem_storage)) != MINI_OK ||
	    bus.inflight_sem == NULL) {
		MT_LOG_ERROR(K_TAG, "FATAL: inflight semaphore create failed");
		mini_sem_destroy(bus.exit_sem);
		bus.exit_sem = NULL;
		mini_mutex_destroy(bus.sub_lock);
		bus.sub_lock = NULL;
		mini_queue_delete(bus.queue);
		bus.queue = NULL;
		return MINI_ERR_NOMEM;
	}
	bus.task = NULL;
#endif

	MINI_ATOMIC_STORE(&bus.count, 0U, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.dropped, 0U, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.post_inflight, 0U, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.is_sealed, false, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.running, false, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.stopping, false, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.inited, true, MINI_RELEASE);

	MT_LOG_INFO(K_TAG, "event bus initialized, queue=%u slots", (unsigned)K_QUEUE_LEN);
	return MINI_OK;
}

/**
 * @brief 订阅事件 ID 区间 (封表前可用, 持锁写入订阅表)
 * @param[in] id_min 最小事件 ID (含)
 * @param[in] id_max 最大事件 ID (含)
 * @param[in] callback 匹配时回调
 * @param[in] user_data 传给 callback 的用户数据
 * @return MINI_OK 成功; MINI_ERR_ISR 中断上下文; MINI_ERR_NOTSUPP 封表;
 *         MINI_ERR_INVAL 参数非法/未初始化; MINI_ERR_TIMEOUT 锁超时; MINI_ERR_NOSPC 表满
 */
mt_err_t event_bus_subscribe(uint32_t id_min, uint32_t id_max, event_callback_t callback,
			     void *user_data)
{
	if (hal_is_in_isr())
		return MINI_ERR_ISR;
	if (!MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE) ||
	    MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE))
		return MINI_ERR_INVAL;
	if (MINI_ATOMIC_LOAD(&bus.is_sealed, MINI_ACQUIRE))
		return MINI_ERR_NOTSUPP;
	if (callback == NULL || bus.sub_lock == NULL || id_min > id_max)
		return MINI_ERR_INVAL;

	if (mini_mutex_lock(bus.sub_lock, MINI_LOCK_TIMEOUT_DEFAULT_MS) != MINI_OK) {
		MT_LOG_ERROR(K_TAG, "Fatal: EventBus subscribe lock timeout (possible deadlock)");
		return MINI_ERR_TIMEOUT;
	}

	mt_err_t ret = MINI_ERR_NOSPC;
	uint32_t idx = MINI_ATOMIC_LOAD(&bus.count, MINI_RELAXED);
	if (MINI_ATOMIC_LOAD(&bus.is_sealed, MINI_RELAXED)) {
		ret = MINI_ERR_NOTSUPP;
	} else if (idx < (uint32_t)K_MAX_SUBSCRIBERS) {
		bus.subscribers[idx].id_min    = id_min;
		bus.subscribers[idx].id_max    = id_max;
		bus.subscribers[idx].callback  = callback;
		bus.subscribers[idx].user_data = user_data;
		/* Release 发布槽位: 确保上方的字段写入对分派侧 Acquire 读取完整可见 */
		MINI_ATOMIC_STORE(&bus.count, idx + 1U, MINI_RELEASE);
		ret = MINI_OK;
	}

	MINI_IGNORE_RESULT(mini_mutex_unlock(bus.sub_lock));
	return ret;
}

/**
 * @brief 事件投递内部实现 (任务态 / ISR 共用)
 * @param[in] id 事件 ID
 * @param[in] arg 事件参数
 * @param[in] from_isr 为 true 时走 ISR 安全入队路径
 * @param[in] px_yield_required ISR 路径下输出是否需要 yield (可为 NULL)
 * @return MINI_OK 入队成功; MINI_ERR_AGAIN 总线未初始化/正在停止/OS 未就绪; MINI_ERR_NOSPC 队列满
 */
static void event_bus_post_release(bool from_isr, bool *px_yield_required)
{
#if !defined(CONFIG_OS_BARE)
	if (MINI_ATOMIC_SUB_FETCH(&bus.post_inflight, 1U, MINI_ACQ_REL) == 0U &&
	    MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE) && bus.inflight_sem != NULL) {
		if (from_isr)
			MINI_IGNORE_RESULT(
				mini_sem_post_from_isr(bus.inflight_sem, px_yield_required));
		else
			MINI_IGNORE_RESULT(mini_sem_post(bus.inflight_sem));
	}
#else
	MINI_UNUSED_PARAM(from_isr);
	MINI_UNUSED_PARAM(px_yield_required);
	MINI_ATOMIC_SUB_FETCH(&bus.post_inflight, 1U, MINI_RELEASE);
#endif
}

static mt_err_t event_bus_post_internal(uint32_t id, uintptr_t arg, bool from_isr,
					bool *px_yield_required)
{
	if (!MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE) ||
	    MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE))
		return MINI_ERR_AGAIN;

	MINI_ATOMIC_ADD_FETCH(&bus.post_inflight, 1U, MINI_ACQ_REL);
	if (MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE) || bus.queue == NULL) {
		event_bus_post_release(from_isr, px_yield_required);
		return MINI_ERR_AGAIN;
	}

	const struct event event = { id, arg };
	bool		   ok;

	if (from_isr)
		ok = mini_queue_send_from_isr(bus.queue, &event, px_yield_required);
	else
		ok = mini_queue_send(bus.queue, &event, 0);

	event_bus_post_release(from_isr, px_yield_required);

	if (!ok) {
		uint32_t cur = MINI_ATOMIC_ADD_FETCH(&bus.dropped, 1U, MINI_RELAXED);
		if (!from_isr && (cur == 1U || (cur % 8U) == 0U))
			MT_LOG_WARN(K_TAG, "event queue full, dropped=%u", (unsigned)cur);
		return MINI_ERR_NOSPC;
	}
	return MINI_OK;
}

/**
 * @brief 任务态 post
 * @param[in] id 事件 ID
 * @param[in] arg 参数
 * @return MINI_OK 成功; MINI_ERR_ISR 中断上下文调用; 其余同 event_bus_post_internal
 */
mt_err_t event_bus_post(uint32_t id, uintptr_t arg)
{
	if (hal_is_in_isr())
		return MINI_ERR_ISR;

	return event_bus_post_internal(id, arg, false, NULL);
}

/**
 * @brief ISR post
 * @param[in] id 事件 ID
 * @param[in] arg 参数
 * @param[in] px_yield_required yield
 * @return MINI_OK 成功; MINI_ERR_AGAIN 未就绪; MINI_ERR_NOSPC 队列满
 */
mt_err_t event_bus_post_from_isr(uint32_t id, uintptr_t arg, bool *px_yield_required)
{
	return event_bus_post_internal(id, arg, true, px_yield_required);
}

/**
 * @brief 丢弃计数
 * @return 次数
 */
size_t event_bus_dropped_count(void)
{
	return (size_t)MINI_ATOMIC_LOAD(&bus.dropped, MINI_RELAXED);
}

/**
 * @brief 启动事件分发
 */
void event_bus_start(void)
{
	if (!MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE) ||
	    MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE) ||
	    MINI_ATOMIC_LOAD(&bus.running, MINI_ACQUIRE) || bus.queue == NULL)
		return;

#if defined(CONFIG_OS_BARE)
	MINI_ATOMIC_STORE(&bus.running, true, MINI_RELEASE);
	MT_LOG_INFO(K_TAG, "event bus started (bare-metal poll mode)");
#else
	if (bus.task != NULL)
		return;

	MINI_ATOMIC_STORE(&bus.running, true, MINI_RELEASE);
	if (mini_task_create_handle("evt_bus", K_DISPATCH_STACK, K_DISPATCH_PRIO,
				    event_bus_dispatch_task, NULL, 0, &bus.task) != MINI_OK ||
	    bus.task == NULL) {
		MINI_ATOMIC_STORE(&bus.running, false, MINI_RELEASE);
		MT_LOG_WARN(K_TAG, "dispatch task create failed");
		return;
	}
	MT_LOG_INFO(K_TAG, "dispatch task started prio %lu", (unsigned long)K_DISPATCH_PRIO);
#endif
}

/**
 * @brief 以"手动推进"方式启动：只置运行标志，不建分发任务
 * @note  给两种场景用：裸机主循环；以及 RTOS 上希望由自己决定何时分发
 *        （比如测试、或在已有任务的循环里 poll）。启动后必须自己调
 *        event_bus_poll()，否则事件只进不出。
 * @return MINI_OK 成功; MINI_ERR_AGAIN 未初始化/正在停止; MINI_ERR_NODEV 无队列;
 *         MINI_ERR_STATE 已经启动过
 */
mt_err_t event_bus_start_poll(void)
{
	if (hal_is_in_isr())
		return MINI_ERR_ISR;
	if (!MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE) || bus.queue == NULL)
		return MINI_ERR_NODEV;
	if (MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE))
		return MINI_ERR_AGAIN;
	if (MINI_ATOMIC_LOAD(&bus.running, MINI_ACQUIRE))
		return MINI_ERR_STATE;
#if !defined(CONFIG_OS_BARE)
	if (bus.task != NULL)
		return MINI_ERR_STATE;
#endif

	MINI_ATOMIC_STORE(&bus.running, true, MINI_RELEASE);
	MT_LOG_INFO(K_TAG, "event bus started (manual poll mode)");
	return MINI_OK;
}

/**
 * @brief 裸机/无后台任务模式下排空并分发队列中的事件
 * @return 本轮实际分发的事件条数
 */
size_t event_bus_poll(void)
{
	if (hal_is_in_isr())
		return 0;
	if (!MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE) ||
	    !MINI_ATOMIC_LOAD(&bus.running, MINI_ACQUIRE) ||
	    MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE) || bus.queue == NULL)
		return 0;

#if !defined(CONFIG_OS_BARE)
	if (bus.task != NULL)
		return 0;
#endif

	size_t	     dispatched = 0;
	struct event event;

	while (dispatched < (size_t)K_QUEUE_LEN && !MINI_ATOMIC_LOAD(&bus.stopping, MINI_ACQUIRE) &&
	       mini_queue_receive(bus.queue, &event, 0)) {
		event_bus_dispatch_one(&event);
		dispatched++;
	}

	return dispatched;
}

/**
 * @brief 停止并销毁 EventBus 资源
 */
void event_bus_stop(void)
{
	if (hal_is_in_isr())
		return;
	if (!MINI_ATOMIC_LOAD(&bus.inited, MINI_ACQUIRE))
		return;

	bool expected_stopping = false;
	if (!MINI_ATOMIC_CAS(&bus.stopping, &expected_stopping, true, MINI_ACQ_REL, MINI_RELAXED))
		return;

#if !defined(CONFIG_OS_BARE)
	if (bus.task != NULL) {
		mini_task_handle_t handle = bus.task;

		/* 唤醒可能阻塞在空队列上的 dispatch 任务 */
		const struct event wakeup = { 0U, 0U };
		MINI_IGNORE_RESULT(mini_queue_send(bus.queue, &wakeup, 0));

		/* 通过信号量阻塞等待任务退出, 替代轮询延时并杜绝已删 TCB 悬空访问 */
		if (bus.exit_sem == NULL ||
		    mini_sem_wait(bus.exit_sem, K_STOP_WAIT_MS) != MINI_OK) {
			MT_LOG_WARN(K_TAG, "dispatch task exit timeout, force deleting");
			mini_task_delete(handle);
		}
		bus.task = NULL;
	}
#endif

	MINI_ATOMIC_STORE(&bus.running, false, MINI_RELEASE);
	MINI_ATOMIC_STORE(&bus.inited, false, MINI_RELEASE);

	/* 等待已在途的非阻塞入队访问全部退出后再销毁队列 */
#if !defined(CONFIG_OS_BARE)
	if (MINI_ATOMIC_LOAD(&bus.post_inflight, MINI_ACQUIRE) != 0U && bus.inflight_sem != NULL)
		MINI_IGNORE_RESULT(mini_sem_wait(bus.inflight_sem, K_STOP_WAIT_MS));
#else
	while (MINI_ATOMIC_LOAD(&bus.post_inflight, MINI_ACQUIRE) != 0U) {
	}
#endif

#if !defined(CONFIG_OS_BARE)
	if (bus.inflight_sem != NULL) {
		mini_sem_destroy(bus.inflight_sem);
		bus.inflight_sem = NULL;
	}
	if (bus.exit_sem != NULL) {
		mini_sem_destroy(bus.exit_sem);
		bus.exit_sem = NULL;
	}
#endif

	if (bus.sub_lock != NULL) {
		mini_mutex_destroy(bus.sub_lock);
		bus.sub_lock = NULL;
	}

	if (bus.queue != NULL) {
		mini_queue_delete(bus.queue);
		bus.queue = NULL;
	}

	MINI_ATOMIC_STORE(&bus.count, 0U, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.is_sealed, false, MINI_RELAXED);
	MINI_ATOMIC_STORE(&bus.stopping, false, MINI_RELEASE);
}

/**
 * @brief 封表
 */
void event_bus_seal(void)
{
	MINI_ATOMIC_STORE(&bus.is_sealed, true, MINI_RELEASE);
}
