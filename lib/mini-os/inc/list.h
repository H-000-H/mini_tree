/**
 * @file list.h
 * @author H-000-H
 * @brief Intrusive circular doubly and singly linked lists.
 * @details Lists use a self-pointing sentinel head: an empty list (or unlinked node
 *          after remove) points to itself, so wrap-around traversals must skip the sentinel.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef LIST_H
#define LIST_H

#include "minierr.h"
#include <mini_config.h>
#include <redef.h>
#if defined(__cplusplus)
extern "C"
{
#endif
// clang-format off
typedef struct mini_os_list_node mini_os_list_t;
struct mini_os_list_node
{
    struct mini_os_list_node* next;
    struct mini_os_list_node* prev;
};

typedef struct mini_os_single_list_node mini_os_single_list_t;
struct mini_os_single_list_node
{
    struct mini_os_single_list_node* next;
};
// clang-format on

/* Circular doubly linked list */

MINI_OS_STATIC_INLINE mini_os_err_t mini_os_list_init(mini_os_list_t* list_node)
{
    if (list_node == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    list_node->next = list_node;
    list_node->prev = list_node;
    return MINI_OS_OK;
}

/** Insert node between prev and next. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_list_add(struct mini_os_list_node* next, struct mini_os_list_node* prev, struct mini_os_list_node* node)
{
    if (next == MINI_OS_NULL || prev == MINI_OS_NULL || node == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    node->next = next;
    node->prev = prev;
    next->prev = node;
    prev->next = node;
    return MINI_OS_OK;
}

/** Append new_node before sentinel head (at the tail of the list). */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_list_tail(struct mini_os_list_node* new_node, struct mini_os_list_node* head)
{
    if (new_node == MINI_OS_NULL || head == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    return mini_os_list_add(head, head->prev, new_node);
}

/**
 * @brief Prepend new_node after sentinel head (at the front of the list).
 * @note Never call mini_os_list_add(head, head, new_node): passing the sentinel
 *       as both neighbors orphans all existing nodes.
 */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_list_head(struct mini_os_list_node* new_node, struct mini_os_list_node* head)
{
    if (new_node == MINI_OS_NULL || head == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    return mini_os_list_add(head->next, head, new_node);
}

/** Unlink node and reset its pointers to itself. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_list_remove(struct mini_os_list_node* node)
{
    if (node == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    node->next->prev = node->prev;
    node->prev->next = node->next;
    node->next = node;
    node->prev = node;
    return MINI_OS_OK;
}

MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_list_is_empty(struct mini_os_list_node* list_node)
{
    if (list_node == MINI_OS_NULL)
        return MINI_OS_FALSE;
    return (list_node->next == list_node);
}

/* Circular singly linked list */

MINI_OS_STATIC_INLINE mini_os_err_t mini_os_single_list_init(struct mini_os_single_list_node* node)
{
    if (node == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    node->next = node;
    return MINI_OS_OK;
}

/** Insert node between prev and next. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_single_list_add(struct mini_os_single_list_node* next, struct mini_os_single_list_node* prev, struct mini_os_single_list_node* node)
{
    if (next == MINI_OS_NULL || prev == MINI_OS_NULL || node == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    node->next = next;
    prev->next = node;
    return MINI_OS_OK;
}

/** Insert node immediately after prev. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_single_list_add_after(struct mini_os_single_list_node* prev, struct mini_os_single_list_node* node) { return mini_os_single_list_add(prev->next, prev, node); }

/** Push node at the front of sentinel head. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_single_list_push_heap(struct mini_os_single_list_node* heap, struct mini_os_single_list_node* node) { return mini_os_single_list_add_after(heap, node); }

/** Unlink node after prev and reset node->next to itself. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_single_list_remove(struct mini_os_single_list_node* node, struct mini_os_single_list_node* prev)
{
    if (node == MINI_OS_NULL || prev == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    prev->next = node->next;
    node->next = node;
    return MINI_OS_OK;
}

MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_single_list_is_empty(struct mini_os_single_list_node* node)
{
    if (node == MINI_OS_NULL)
        return MINI_OS_FALSE;
    return (node->next == node) ? MINI_OS_TRUE : MINI_OS_FALSE;
}

#if defined(__cplusplus)
}
#endif

#endif
