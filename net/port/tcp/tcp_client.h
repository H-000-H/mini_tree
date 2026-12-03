/**
 * @file tcp_client.h
 * @author H-000-H
 * @brief tcp Client (lwIP netconn 驱动)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef TCP_CLIENT_H
#define TCP_CLIENT_H
#ifdef __cplusplus
extern "C" {
#endif
#include "buffer.h"
#include "lwip/pbuf.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"
#include <string.h>
#ifndef CONFIG_TCP_CLIENT_RX_BUFFER_SIZE
#define TCP_CLIENT_RX_BUFFER_SIZE 1024
#else
#define TCP_CLIENT_RX_BUFFER_SIZE CONFIG_TCP_CLIENT_RX_BUFFER_SIZE
#endif

#ifndef CONFIG_TCP_CLIENT_TX_BUFFER_SIZE
#define TCP_CLIENT_TX_BUFFER_SIZE 1024
#else
#define TCP_CLIENT_TX_BUFFER_SIZE CONFIG_TCP_CLIENT_TX_BUFFER_SIZE
#endif

/** @brief 单次交给 lwIP 的最大发送块, 也是 tx_staging 的大小 */
#ifndef CONFIG_TCP_CLIENT_TX_CHUNK_SIZE
#define TCP_CLIENT_TX_CHUNK_SIZE 128
#else
#define TCP_CLIENT_TX_CHUNK_SIZE CONFIG_TCP_CLIENT_TX_CHUNK_SIZE
#endif

/**@brief TCP 客户端接收和发送数据的字节的颗粒度 */
#ifndef CONFIG_TCP_CLIENT_RX_TX_BYTE_TYPE
#define TCP_CLIENT_RX_TX_BYTE_TYPE 1
#else
#define TCP_CLIENT_RX_TX_BYTE_TYPE CONFIG_TCP_CLIENT_RX_TX_BYTE_TYPE
#endif

#ifndef __cplusplus
typedef struct tcp_client_context tcp_client_context; /* 仅 C 需要 */
#endif

/** @brief 连接状态 */
enum tcp_client_state
{
	TCP_CLIENT_STATE_IDLE = 0, /**< 未启动 */
	TCP_CLIENT_STATE_CONNECTING, /**< 已发起, 等待握手 */
	TCP_CLIENT_STATE_CONNECTED,  /**< 已连接 */
	TCP_CLIENT_STATE_DISCONNECTED, /**< 已断开 */
	TCP_CLIENT_STATE_ERROR,	       /**< 链路错误 */
};

#ifndef __cplusplus
typedef struct tcp_client_options tcp_client_options;
#endif

/**
 * @brief 连接配置 (参数集中传入, 不散落在调用点上)
 * @note  connect_timeout_ms / recv_timeout_ms 为 0 时用内部默认值
 */
struct tcp_client_options {
	const char *host;		 /**< 服务器 IP 字符串 */
	uint16_t    port;		 /**< 服务器端口 */
	uint32_t    connect_timeout_ms;	 /**< 建连超时 (0=默认) */
	uint32_t    recv_timeout_ms;	 /**< 单次接收等待 (0=不等待) */
};

/** @brief 状态变化回调 */
typedef void (*tcp_client_state_cb_t)(struct tcp_client_context *ctx,
				      enum tcp_client_state state, void *user);

/**
 * @brief TCP 客户端上下文结构体
 */
struct tcp_client_context {
	const char	    *server_ip;				   /**< 服务器 IP 地址字符串 */
	uint16_t	     port;				   /**< 服务器端口 */
	struct tcp_pcb	    *pcb;				   /**< TCP 控制块 */
	volatile bool	     is_connected;			   /**< 是否已连接 */
	struct fifo_uni_spsc rx_fifo;				   /**< 接收 FIFO */
	struct fifo_uni_spsc tx_fifo;				   /**< 发送 FIFO */
	uint8_t		     tx_buffer[TCP_CLIENT_TX_BUFFER_SIZE]; /**< 发送物理缓冲区 */
	uint8_t		     rx_buffer[TCP_CLIENT_RX_BUFFER_SIZE]; /**< 接收物理缓冲区 */
	uint8_t tx_staging[TCP_CLIENT_TX_CHUNK_SIZE]; /**< 已从 TX FIFO 取出、尚未写入 lwIP 的数据
						       */
	uint16_t tx_staging_len;		      /**< tx_staging 中的有效字节数 */
#if NO_SYS == 0
	sys_mutex_t tx_lock; /**< 保护 tx_fifo / tx_staging (仅 RTOS 模式) */
#endif

	/* 配置与事件回调 */
	struct tcp_client_options options;   /**< start() 时保存的配置 */
	tcp_client_state_cb_t	   state_cb; /**< 状态回调 (可为 NULL) */
	void			  *state_user;	 /**< 回调用户数据 */
	enum tcp_client_state	   state;	 /**< 当前状态 */
};


/**
 * @brief 启动连接: 配置集中在 options 里
 * @return int ERR_OK 已发起; 其它为参数/资源错误
 */
int tcp_client_start(struct tcp_client_context *ctx, const struct tcp_client_options *opt);

/**
 * @brief 停止连接, 可重复调用
 */
void tcp_client_stop(struct tcp_client_context *ctx);

/**
 * @brief 注册状态回调 ( 的 stateChanged 信号)
 */
void tcp_client_set_state_callback(struct tcp_client_context *ctx,
				   tcp_client_state_cb_t cb, void *user);

/**
 * @brief 发送数据（将数据写入 TX FIFO 并尝试推送给底层 TCP）
 * @param[in] ctx   客户端上下文
 * @param[in] data  待发送数据
 * @param[in] len   数据长度
 * @param[out] sent_len 返回实际发送的字节数
 * @return ERR_OK 成功, 其它为错误码
 */
int tcp_client_send(struct tcp_client_context *ctx, const void *data, uint16_t len,
		    uint16_t *sent_len);

/**
 * @brief 从接收缓冲读取数据
 * @param[in]  ctx      客户端上下文
 * @param[out] buf      目标存储缓冲
 * @param[in]  len      期望读取的最大长度
 * @param[out] recv_len 实际读取到的字节数
 * @return ERR_OK 成功, 其它为错误码
 */
int tcp_client_read(struct tcp_client_context *ctx, void *buf, uint16_t len, uint16_t *recv_len);


/**
 * @brief 触发刷新 TX FIFO 中排队的数据到网卡 (可在定时器或主循环中周期调用实际是调用tcp_write
 * 只是发到缓冲区)
 * @param[in] ctx   客户端上下文
 * @return ERR_OK 成功, 其它为错误码
 * @note 限制了最大发送块大小为 128 字节
 * (合适大小不建议去修改里面的逻辑了除非你真的需要更大的块大小)
 */
int tcp_client_poll_send(struct tcp_client_context *ctx);
#ifdef __cplusplus
}
#endif
#endif
