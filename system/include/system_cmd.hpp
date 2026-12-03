/**
 * @file system_cmd.hpp
 * @author H-000-H
 * @brief 系统命令注册与分发器 (System Command Dispatcher)
 * @note  零堆类型擦除: 固定容量内联存储 (SBO) 原地构造闭包, 杜绝 malloc/new;
 *        支持函数指针 / 无捕获与有状态 Lambda / 仿函数
 * @note  零开销类型校验: 模板静态局部变量唯一地址生成 TypeIdToken, 兼容 -fno-rtti 下强校验入参与上下文, 阻断非法类型强转
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "mini_critical.h"
#include "status.h"
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

#ifndef SYS_CMD_MAX_NAME_LEN
#ifdef CONFIG_SYS_CMD_MAX_NAME_LEN
#define SYS_CMD_MAX_NAME_LEN CONFIG_SYS_CMD_MAX_NAME_LEN
#else
#define SYS_CMD_MAX_NAME_LEN 16 /**< 命令字符串最大长度限制 (包含末尾 '\0' 截断符) */
#endif
#endif

#ifndef SYS_CMD_MAX_COUNT
#ifdef CONFIG_SYS_CMD_MAX_COUNT
#define SYS_CMD_MAX_COUNT CONFIG_SYS_CMD_MAX_COUNT
#else
#define SYS_CMD_MAX_COUNT 8 /**< 静态命令查找表最大容量限制 */
#endif
#endif

/**
 * @def SYS_CMD_WRAPPER_FN_SZ
 * @brief handler 内联存储容量 (字节)。
 * @note 必须足以容纳被注册 callable 对象的闭包捕获状态与内部结构。
 *       若捕获内容超限, 编译期 static_assert 会报错, 此时按需调大此宏即可。
 */
#ifndef SYS_CMD_WRAPPER_FN_SZ
#ifdef CONFIG_SYS_CMD_WRAPPER_FN_SZ
#define SYS_CMD_WRAPPER_FN_SZ CONFIG_SYS_CMD_WRAPPER_FN_SZ
#else
#define SYS_CMD_WRAPPER_FN_SZ 32
#endif
#endif

/**
 * @class SystemCmd
 * @brief 系统命令路由与分发控制器
 * @note  普通类, 由调用方自行持有实例; 命令表随实例分配, 不提供全局单例。
 */
class SystemCmd
{
private:
    static constexpr size_t MaxNameLen = SYS_CMD_MAX_NAME_LEN; /**< 命令名最大字符数 (含 '\0') */
    static constexpr size_t MaxCommands = SYS_CMD_MAX_COUNT;   /**< 最大可注册命令节点总数 */

    /* 轻量 RTTI: 基于静态变量地址实现的编译期类型指纹 */

    /**
     * @brief 类型身份令牌指针
     * @note 指向全局唯一的静态标志变量, 其地址作为类型的唯一指纹
     */
    using TypeIdToken = const void*;

    /**
     * @brief 固定容量内联 callable (零堆 SBO)
     * @details 在 SYS_CMD_WRAPPER_FN_SZ 字节的内联空间内原地构造任意 callable,
     *          通过函数指针跳板完成调用 / 拷贝 / 析构, 不进行任何堆分配。
     */
    class RawHandler
    {
    public:
        RawHandler() = default;

        RawHandler(const RawHandler& other)
        {
            copy_from(other);
        }

        RawHandler& operator=(const RawHandler& other)
        {
            if(this != &other)
            {
                reset();
                copy_from(other);
            }
            return *this;
        }

        ~RawHandler()
        {
            reset();
        }

        /**
         * @brief 原地构造目标 callable
         * @tparam Args 入参类型 (void 表示无参数)
         * @tparam Ctx  上下文类型 (void 表示无上下文)
         * @tparam F    callable 类型
         * @param[in] f 待存储的 callable
         */
        template <typename Args, typename Ctx, typename F>
        void emplace(F&& f)
        {
            static_assert(sizeof(F) <= SYS_CMD_WRAPPER_FN_SZ,
                          "SystemCmd handler exceeds SYS_CMD_WRAPPER_FN_SZ");
            static_assert(alignof(F) <= alignof(std::max_align_t),
                          "SystemCmd handler alignment exceeds std::max_align_t");

            new(static_cast<void*>(storage_)) F(std::forward<F>(f));
            invoke_  = &invoke_typed<Args, Ctx, F>;
            copy_    = &copy_typed<F>;
            destroy_ = &destroy_typed<F>;
        }

        /**
         * @brief 调用已存储的 callable
         * @param[in] arg 参数原始字节流
         * @param[in] len 参数字节数
         * @param[in] ctx 上下文指针
         * @return callable 的 bool 返回值; 未存储任何 callable 时返回 false
         */
        bool operator()(const void* arg, size_t len, void* ctx) const
        {
            return (invoke_ != nullptr) && invoke_(storage_, arg, len, ctx);
        }

    private:
        void reset()
        {
            if(destroy_ != nullptr)
                destroy_(storage_);

            invoke_  = nullptr;
            copy_    = nullptr;
            destroy_ = nullptr;
        }

        void copy_from(const RawHandler& other)
        {
            invoke_  = other.invoke_;
            copy_    = other.copy_;
            destroy_ = other.destroy_;

            if(copy_ != nullptr)
                copy_(storage_, other.storage_);
        }

        template <typename Args, typename Ctx, typename F>
        static bool invoke_typed(void* fn_ptr, const void* arg, size_t len, void* ctx)
        {
            return dispatch_arg<Args, Ctx>(static_cast<F*>(fn_ptr), arg, len, ctx,
                                           std::is_void<Args>(), std::is_void<Ctx>());
        }

        /* 分支 1: 无参数命令 (Args == void), 无上下文 */
        template <typename Args, typename Ctx, typename F>
        static bool dispatch_arg(F* fn, const void*, size_t, void*, std::true_type,
                                 std::true_type)
        {
            return (*fn)();
        }

        /* 分支 2: 无参数命令 (Args == void), 带上下文 */
        template <typename Args, typename Ctx, typename F>
        static bool dispatch_arg(F* fn, const void*, size_t, void* ctx, std::true_type,
                                 std::false_type)
        {
            return (ctx != nullptr) && (*fn)(static_cast<Ctx*>(ctx));
        }

        /* 分支 3: 带参数命令 (Args != void), 无上下文 */
        template <typename Args, typename Ctx, typename F>
        static bool dispatch_arg(F* fn, const void* arg, size_t len, void*, std::false_type,
                                 std::true_type)
        {
            static_assert(std::is_trivially_copyable<Args>::value,
                          "Args must be trivially copyable");

            if((arg == nullptr) || (len < sizeof(Args)))
                return false;

            alignas(Args) unsigned char arg_buf[sizeof(Args)];
            MINI_MEM_COPY(arg_buf, arg, sizeof(Args));
            const Args& typed_arg = *reinterpret_cast<const Args*>(arg_buf);

            return (*fn)(typed_arg, nullptr);
        }

        /* 分支 4: 带参数命令 (Args != void), 带上下文 */
        template <typename Args, typename Ctx, typename F>
        static bool dispatch_arg(F* fn, const void* arg, size_t len, void* ctx,
                                 std::false_type, std::false_type)
        {
            static_assert(std::is_trivially_copyable<Args>::value,
                          "Args must be trivially copyable");

            if((arg == nullptr) || (len < sizeof(Args)))
                return false;

            alignas(Args) unsigned char arg_buf[sizeof(Args)];
            MINI_MEM_COPY(arg_buf, arg, sizeof(Args));
            const Args& typed_arg = *reinterpret_cast<const Args*>(arg_buf);

            return (ctx != nullptr) && (*fn)(typed_arg, static_cast<Ctx*>(ctx));
        }

        template <typename F>
        static void copy_typed(void* dst, const void* src)
        {
            new(dst) F(*static_cast<const F*>(src));
        }

        template <typename F>
        static void destroy_typed(void* fn_ptr)
        {
            static_cast<F*>(fn_ptr)->~F();
        }

        alignas(std::max_align_t) mutable unsigned char storage_[SYS_CMD_WRAPPER_FN_SZ];
        bool (*invoke_)(void*, const void*, size_t, void*) = nullptr; /**< 调用跳板 */
        void (*copy_)(void*, const void*)                  = nullptr; /**< 拷贝跳板 */
        void (*destroy_)(void*)                            = nullptr; /**< 析构跳板 */
    };

    /**
     * @brief 命令分发节点
     */
    struct HandlerNode
    {
        RawHandler  wrapper_; /**< 类型擦除后的闭包包装体 */
        TypeIdToken args_id_; /**< 注册时绑定的入参类型令牌 (分发时做强一致校验) */
        TypeIdToken ctx_id_;  /**< 注册时绑定的上下文类型令牌 (分发时做强一致校验) */
    };

    /**
     * @brief 命令实体存储单元
     */
    struct CmdEntry
    {
        char        name_[MaxNameLen]; /**< 拷贝保存的命令名字符串 (零堆分配) */
        HandlerNode node_;             /**< 对应的处理节点 (包装函数与类型令牌) */
    };

    CmdEntry entries_[MaxCommands]; /**< 连续内存的命令节点静态数组 */
    size_t   count_;                /**< 当前数组中已登记的有效命令节点数 */

    /**
     * @brief 底层统一注册实现
     * @param[in] name     命令名
     * @param[in] wrapper  已完成类型擦除的闭包对象
     * @param[in] args_id  参数类型令牌
     * @param[in] ctx_id   上下文类型令牌
     * @return 状态码 (处理临界区加锁、重名检测、静态表扩容检查)
     */
    int register_raw(const char* name, const RawHandler& wrapper, TypeIdToken args_id,
                     TypeIdToken ctx_id);

public:
    SystemCmd();                                     /**< 构造空命令表 */
    ~SystemCmd() = default;                          /**< 默认析构函数 */
    SystemCmd(const SystemCmd&) = delete;            /**< 禁用拷贝构造 */
    SystemCmd& operator=(const SystemCmd&) = delete; /**< 禁用拷贝赋值 */

    /**
     * @brief 获取指定类型的全局唯一身份令牌 (轻量 RTTI)
     * @tparam T 目标类型
     * @return TypeIdToken 对应类型的静态地址标识
     * @note 即使全局禁用 RTTI (-fno-rtti), 编译器仍能为每个特化生成独立的变量地址。
     */
    template <typename T>
    static TypeIdToken get_type_id()
    {
        static const char kTypeMarker = 0;
        return static_cast<TypeIdToken>(&kTypeMarker);
    }

    /**
     * @brief 注册强类型系统命令
     * @tparam Args 入参结构体类型 (传入 void 代表该命令无输入参数)
     * @tparam Ctx  上下文对象类型 (传入 void 代表无需外部环境指针)
     * @tparam F    可调用对象类型 (函数指针 / 泛型 Lambda / 仿函数)
     * @param[in] name 命令标识名 (必须以 '\0' 结尾, 长度受限于 MaxNameLen)
     * @param[in] f    用户处理函数:
     *                 - 若 Args=void, Ctx=void: 签名需兼容 bool()
     *                 - 若 Args!=void, Ctx=void: 签名需兼容 bool(const Args&) 或 bool(const Args&, void*)
     *                 - 若 Args!=void, Ctx!=void: 签名需兼容 bool(const Args&, Ctx*)
     *                 - 闭包捕获体积严禁超出 SYS_CMD_WRAPPER_FN_SZ 字节
     * @retval MINI_OK           注册成功
     * @retval MINI_ERR_INVAL    入参非法 (空指针或命令名字节数超标)
     * @retval MINI_ERR_NOSPC    命令表已满 (超出 MaxCommands 预设容量)
     * @retval MINI_ERR_BUSY     该命令名已被注册 (禁止重复注册同名命令)
     */
    template <typename Args, typename Ctx = void, typename F>
    int register_cmd(const char* name, F&& f)
    {
        RawHandler wrapper;
        wrapper.template emplace<Args, Ctx>(std::forward<F>(f));
        return register_raw(name, wrapper, get_type_id<Args>(), get_type_id<Ctx>());
    }

    /**
     * @brief 原始底层命令分发 (支持手动跳过部分类型检查)
     * @param[in] name             命令标识名
     * @param[in] arg              输入参数二进制数据指针 (可为 nullptr)
     * @param[in] arg_len          输入参数数据长度 (字节数)
     * @param[in] ctx              运行时上下文指针 (可为 nullptr)
     * @param[in] expected_args_id 预期的入参类型令牌 (为 nullptr 时跳过参数类型校验)
     * @param[in] expected_ctx_id  预期的上下文类型令牌 (为 nullptr 时跳过上下文类型校验)
     * @retval MINI_OK           命令执行成功且闭包返回 true
     * @retval MINI_ERR_INVAL    入参指针非法, 或用户回调返回 false
     * @retval MINI_ERR_NODEV    命令未在表中
     * @retval MINI_ERR_NOTSUPP  类型令牌校验失败 (参数/上下文类型不匹配)
     */
    int dispatch(const char* name, const void* arg, size_t arg_len, void* ctx = nullptr,
                 TypeIdToken expected_args_id = nullptr,
                 TypeIdToken expected_ctx_id = nullptr) const;

    /**
     * @brief 类型安全命令分发 (携带强类型参数 + 可选上下文)
     * @tparam Args 匹配的参数类型
     * @tparam Ctx  匹配的上下文类型
     * @param[in] name 命令名
     * @param[in] arg  强类型入参对象常量引用 (内部按字节取地址分发)
     * @param[in] ctx  强类型上下文指针 (默认为 nullptr)
     * @return 状态码 (参见 dispatch)
     */
    template <typename Args, typename Ctx = void>
    int dispatch_secure(const char* name, const Args& arg, Ctx* ctx = nullptr) const
    {
        return dispatch(name, &arg, sizeof(Args), ctx, get_type_id<Args>(), get_type_id<Ctx>());
    }

    /**
     * @brief 类型安全命令分发 (无输入参数, 仅携带可选上下文)
     * @tparam Ctx  匹配的上下文类型
     * @param[in] name 命令名
     * @param[in] ctx  强类型上下文指针 (默认为 nullptr)
     * @return 状态码 (参见 dispatch)
     */
    template <typename Ctx = void>
    int dispatch_secure(const char* name, Ctx* ctx = nullptr) const
    {
        return dispatch(name, nullptr, 0, ctx, get_type_id<void>(), get_type_id<Ctx>());
    }

    /**
     * @brief 注销指定名称的命令
     * @param[in] name 待注销的命令名称
     * @retval MINI_OK           注销成功
     * @retval MINI_ERR_INVAL    命令名指针为空
     * @retval MINI_ERR_NODEV    该命令未在表中, 无需注销
     */
    int unregister_cmd(const char* name);

    /**
     * @brief 查询指定命令是否已被注册
     * @param[in] name 命令名
     * @return true 已注册; false 未注册
     */
    bool has_cmd(const char* name) const;

    /**
     * @brief 获取当前系统中已注册的命令总数
     * @return size_t 已注册命令条目数
     */
    size_t count() const;
};
