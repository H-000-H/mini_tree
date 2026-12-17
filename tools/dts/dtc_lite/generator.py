"""C 代码生成器 — 输出只读设备表、拓扑 probe 顺序表与编译期容量宏.

功能:
  * 生成 `board_nodes.h` / `board_devtable.h` / `board_devtable.c` / `board_probe.c` /
    `board_handles.h` / `dt_config_gen.h` 及 `dt_used_drivers.txt`。
注意:
  * 采用原子写 + 内容比对 (`_write_if_changed`)，输出无变化时不更新时间戳，避免触发多余重编。
  * 非激活节点 (`disabled`/`reserved`/`fail*`) 不生成驱动强符号引用，也不计入 `DTC_GEN_COUNT_*` 池容量。
"""

from __future__ import annotations

from pathlib import Path
import re
from typing import Dict, List, Optional, Set, Tuple

from .compiler import DTSCompiler
from .dts_ast import DtsNode, DtsProperty
from .platform import is_platform_node


def _c_escape(text: str) -> str:
    """转义 C 字符串字面量中的特殊字符."""
    return (
        text.replace('\\', '\\\\')
        .replace('"', '\\"')
        .replace('\n', '\\n')
        .replace('\r', '\\r')
        .replace('\t', '\\t')
    )


class CGenerator:
    """根据 DTSCompiler 编译结果生成板级 C/H 文件."""

    def __init__(self, compiler: DTSCompiler, output_dir: Path) -> None:
        self.compiler: DTSCompiler = compiler
        self.output_dir: Path = output_dir
        self.output_dir.mkdir(parents=True, exist_ok=True)

    def _atomic_write(self, path: Path, content: str) -> None:
        if not content.endswith('\n'):
            content += '\n'
        tmp = path.with_name(path.name + '.tmp')
        try:
            tmp.write_text(content, encoding='utf-8')
            tmp.replace(path)
        except Exception:
            tmp.unlink(missing_ok=True)
            raise

    def _write_if_changed(self, path: Path, content: str) -> None:
        if not content.endswith('\n'):
            content += '\n'
        try:
            display = str(path.relative_to(Path.cwd()))
        except ValueError:
            display = path.name
        if path.exists() and path.read_text(encoding='utf-8') == content:
            print(f"  [keep] {display}")
            return
        self._atomic_write(path, content)
        print(f"  [gen]  {display}")

    def gen_all(self) -> None:
        self._gen_board_nodes_h()
        self._gen_board_devtable_h()
        self._gen_board_devtable_c()
        self._gen_board_probe_c()
        self._gen_board_handles_h()
        self._gen_dt_config_h()

    def _snake_name(self, name: str) -> str:
        return self._c_safe_name(name).upper()

    def _c_safe_name(self, name: str) -> str:
        for ch in ('@', '-', '.', '/', ',', '+'):
            name = name.replace(ch, '_')
        return name

    def _generate_includes(self) -> str:
        return '\n'.join((
            '#include <stdint.h>',
            '#include <stddef.h>',
            '#include <stdbool.h>',
            '#include <string.h>',
        ))

    def _lock_slot_map(self) -> Tuple[List[int], int]:
        """给「设备树 okay 且绑定到真实驱动」的节点分配紧凑的运行时锁槽位.

        跳过 disabled / direct / 无驱动(平台容器/根节点) 节点, 它们不走 VFS 运行时
        设备锁, 无需占用 per-device 锁存储。
        """
        devs = self.compiler.device_list
        slots = [-1] * len(devs)
        count = 0
        for i, dev in enumerate(devs):
            if self.compiler.is_device_disabled(dev):
                continue
            if dev.get_prop('direct'):
                continue
            compat = self.compiler.resolve_compatible(dev)
            if not compat or compat not in self.compiler.driver_map:
                continue
            slots[i] = count
            count += 1
        return slots, count

    def _active_node_ids(self) -> Set[int]:
        return {id(d) for d in self.compiler.device_list}

    def _gen_board_nodes_h(self) -> None:
        devs = self.compiler.device_list
        active_ids = self._active_node_ids()
        path = self.output_dir / 'board_nodes.h'

        lines: List[str] = [
            '#ifndef BOARD_NODES_H',
            '#define BOARD_NODES_H',
            '',
            '#include <stdint.h>',
            '',
            '/* ===== 设备 ID 枚举 (自动生成) ===== */',
            'typedef enum {',
        ]

        for i, dev in enumerate(devs):
            lines.append(f'    DEV_ID_{self._snake_name(dev.name)} = {i},')

        lines += [
            f'    DEV_ID_COUNT = {len(devs)}',
            '} device_id_t;',
            '',
        ]

        if self.compiler.chosen_map:
            lines.append('/* ===== chosen 设备 ===== */')
            for key, node in self.compiler.chosen_map.items():
                if id(node) not in active_ids:
                    lines.append(f'/* CHOSEN_{self._snake_name(key)}: target disabled, skipped */')
                    continue
                lines.append(f'#define CHOSEN_{self._snake_name(key)}    DEV_ID_{self._snake_name(node.name)}')
            lines.append('')

        if self.compiler.alias_map:
            lines.append('/* ===== alias 宏 ===== */')
            for key, node in self.compiler.alias_map.items():
                if id(node) not in active_ids:
                    lines.append(f'/* ALIAS_{self._snake_name(key)}: target disabled, skipped */')
                    continue
                lines.append(f'#define ALIAS_{self._snake_name(key)}      DEV_ID_{self._snake_name(node.name)}')
            lines.append('')

        lines.extend(('#endif /* BOARD_NODES_H */', ''))
        self._write_if_changed(path, '\n'.join(lines))

    def _gen_board_devtable_h(self) -> None:
        _lock_slots, lock_slot_count = self._lock_slot_map()
        path = self.output_dir / 'board_devtable.h'
        lines: List[str] = [
            '#ifndef BOARD_DEVTABLE_H',
            '#define BOARD_DEVTABLE_H',
            '',
            '#include "board_nodes.h"',
            '#include "device.h"',
            '',
            '#ifdef __cplusplus',
            'extern "C" {',
            '#endif',
            '',
            'const struct device_node* board_node_get(device_id_t id);',
            'int board_dev_count(void);',
            'device_id_t board_dev_find(const char* name);',
            'device_id_t board_dev_find_by_compat(const char* compatible);',
            'device_id_t board_dev_find_by_label(const char* label);',
            '',
            'struct device* board_dev_get(device_id_t id);',
            '',
            'const device_id_t* board_probe_order(void);',
            'int board_probe_order_count(void);',
            '',
            'typedef mt_err_t (*probe_fn_t)(struct device*);',
            'typedef mt_err_t (*remove_fn_t)(struct device*);',
            'probe_fn_t board_probe_get_fn(device_id_t id);',
            'remove_fn_t board_remove_get_fn(device_id_t id);',
            '',
            'const device_id_t* board_cascade_get(device_id_t id, int* count);',
            'const device_id_t* board_children_get(device_id_t id, int* count);',
            '',
            '/* 运行时设备锁槽位: 仅 status!=disabled && 非 direct && 绑定真实驱动的节点 */',
            f'#define BOARD_DEV_LOCK_COUNT {lock_slot_count}',
            'int board_dev_lock_slot(device_id_t id);',
            '',
            '#ifdef __cplusplus',
            '}',
            '#endif',
            '',
            '#endif /* BOARD_DEVTABLE_H */',
        ]
        self._write_if_changed(path, '\n'.join(lines))

    def _gen_board_devtable_c(self) -> None:
        devs = self.compiler.device_list
        path = self.output_dir / 'board_devtable.c'
        excluded_props: Tuple[str, ...] = (
            'compatible', 'depends-on', 'depends_on', 'status', 'criticality', 'direct',
            '#address-cells', '#size-cells', '#interrupt-cells', 'ranges',
        )

        prop_arrays: List[str] = []
        dep_arrays: List[str] = []

        for dev in devs:
            safe = self._c_safe_name(dev.name)
            prop_list = [p for p in dev.props if p.name not in excluded_props]
            if prop_list:
                prop_arrays.append(f'/* {dev.path} */')
                for idx, p in enumerate(prop_list):
                    if p.ints and len(p.ints) > 1:
                        vals = ', '.join(f'(int32_t){hex(v & 0xFFFFFFFF)}u' for v in p.ints)
                        prop_arrays.append(f'static const int32_t DEV_{safe}_arr_{idx}[] = {{ {vals} }};')
                prop_arrays.append(f'static const struct device_property DEV_{safe}_props[] = {{')
                for idx, p in enumerate(prop_list):
                    k = _c_escape(p.name)
                    if p.ints and len(p.ints) == 1:
                        prop_arrays.append(
                            f'    {{"{k}", DEVICE_PROP_INT, 1U, {{ .int_val = (int32_t){hex(p.ints[0] & 0xFFFFFFFF)}u }}}},'
                        )
                    elif p.ints and len(p.ints) > 1:
                        prop_arrays.append(
                            f'    {{"{k}", DEVICE_PROP_INT_ARRAY, {len(p.ints)}U, {{ .int_arr = DEV_{safe}_arr_{idx} }}}},'
                        )
                    else:
                        val = p.strings[0] if p.strings else (p.phandles[0] if p.phandles else '')
                        prop_arrays.append(
                            f'    {{"{k}", DEVICE_PROP_STR, 0U, {{ .str = "{_c_escape(val)}" }}}},'
                        )
                prop_arrays.append('};')
                prop_arrays.append('')

        label_to_idx: Dict[str, int] = {}
        for i, dev in enumerate(devs):
            if dev.label:
                label_to_idx[dev.label] = i
            for extra in dev.extra_labels:
                label_to_idx[extra] = i

        for dev in devs:
            safe = self._c_safe_name(dev.name)
            dep_ids = [label_to_idx[d] for d in self.compiler.get_device_deps(dev) if d in label_to_idx]
            if dep_ids:
                dep_arrays.append(f'static const device_id_t DEV_{safe}_deps[] = {{')
                dep_arrays.append(f'    {", ".join(f"DEV_ID_{self._snake_name(devs[di].name)}" for di in dep_ids)},')
                dep_arrays.append('};')
                dep_arrays.append('')

        reg_data_arrays: List[str] = []
        reg_arrays: List[str] = []
        reg_info_map: Dict[int, Tuple[int, str]] = {}
        for i, dev in enumerate(devs):
            safe = self._c_safe_name(dev.name)
            reg_prop = dev.get_prop('reg')
            if not reg_prop or not reg_prop.ints:
                reg_info_map[i] = (0, 'NULL')
                continue

            ac, sc = self.compiler._resolve_address_cells(dev)
            ints = reg_prop.ints
            entry_size = ac + sc
            if entry_size <= 0:
                reg_info_map[i] = (0, 'NULL')
                continue

            entries: List[Tuple[List[int], List[int]]] = []
            for j in range(0, len(ints), entry_size):
                chunk = ints[j:j + entry_size]
                entries.append((chunk[:ac], chunk[ac:] if sc > 0 else []))

            flat = [hex(v) for addr_part, size_part in entries for v in (addr_part + size_part)]
            reg_data_arrays.extend((
                f'static const uint32_t DEV_{safe}_REG_DATA[] = {{',
                f'    {", ".join(flat)},',
                '};',
            ))

            offset = 0
            reg_entries: List[str] = []
            for addr_part, size_part in entries:
                size_ref = 'NULL' if sc == 0 else f'&DEV_{safe}_REG_DATA[{offset + len(addr_part)}]'
                reg_entries.append(
                    f'    {{ .addr = &DEV_{safe}_REG_DATA[{offset}], .addr_cells = {ac},'
                    f' .size = {size_ref}, .size_cells = {sc} }},'
                )
                offset += len(addr_part) + len(size_part)

            reg_arr_name = f'DEV_{safe}_REGS'
            reg_arrays.append(f'static const struct device_reg {reg_arr_name}[] = {{')
            reg_arrays.extend(reg_entries)
            reg_arrays.extend(('};', ''))
            reg_info_map[i] = (len(entries), reg_arr_name)

        irq_arrays: List[str] = []
        irq_info_map: Dict[int, Tuple[int, str]] = {}
        for i, dev in enumerate(devs):
            safe_i = self._c_safe_name(dev.name)
            irq_list = self.compiler.device_irq_info[i] if i < len(self.compiler.device_irq_info) else []
            if not irq_list:
                irq_info_map[i] = (0, 'NULL')
                continue
            irq_arr_name = f'DEV_{safe_i}_IRQS'
            irq_arrays.append(f'static const struct device_irq {irq_arr_name}[] = {{')
            for irq, typ, flags in irq_list:
                irq_arrays.append(f'    {{ .irq = {irq}, .type = {typ}, .flags = {flags} }},')
            irq_arrays.extend(('};', ''))
            irq_info_map[i] = (len(irq_list), irq_arr_name)

        node_entries: List[str] = []
        crit_map = {
            'fatal': 'DEVICE_CRIT_FATAL',
            'warning': 'DEVICE_CRIT_WARNING',
            'ignore': 'DEVICE_CRIT_IGNORE',
        }
        for i, dev in enumerate(devs):
            safe = self._c_safe_name(dev.name)
            compat_str = self.compiler.resolve_compatible(dev)
            status_val = 'DEVICE_STATUS_DISABLED' if self.compiler.is_device_disabled(dev) else 'DEVICE_STATUS_READY'

            crit_prop = dev.get_prop('criticality')
            crit_val = (
                crit_map.get(crit_prop.strings[0].lower(), 'DEVICE_CRIT_WARNING')
                if crit_prop and crit_prop.strings
                else 'DEVICE_CRIT_WARNING'
            )

            kept_props = [p for p in dev.props if p.name not in excluded_props]
            prop_ref = f'DEV_{safe}_props' if kept_props else 'NULL'

            valid_deps = [d for d in self.compiler.get_device_deps(dev) if d in label_to_idx]
            dep_ref = f'DEV_{safe}_deps' if valid_deps else 'NULL'
            flags_val = 'DEVICE_FLAG_DIRECT' if dev.get_prop('direct') else '0'
            reg_count, reg_ref = reg_info_map[i]
            irq_count, irq_ref = irq_info_map[i]

            node_entries.append(
                f'    [DEV_ID_{self._snake_name(dev.name)}] = {{\n'
                f'        .name       = "{_c_escape(dev.name)}",\n'
                f'        .label      = "{_c_escape(dev.label or "")}",\n'
                f'        .compatible = "{_c_escape(compat_str)}",\n'
                f'        .path       = "{_c_escape(dev.path)}",\n'
                f'        .status     = {status_val},\n'
                f'        .criticality = {crit_val},\n'
                f'        .flags      = {flags_val},\n'
                f'        .prop_count = {len(kept_props)},\n'
                f'        .props      = {prop_ref},\n'
                f'        .dep_count  = {len(valid_deps)},\n'
                f'        .deps       = (const device_id_t*){dep_ref},\n'
                f'        .reg_count  = {reg_count},\n'
                f'        .regs       = (const struct device_reg*){reg_ref},\n'
                f'        .irq_count  = {irq_count},\n'
                f'        .irqs       = (const struct device_irq*){irq_ref},\n'
                f'    }},'
            )

        lines: List[str] = [
            '#include "board_nodes.h"',
            '#include "board_devtable.h"',
            '#include "device.h"',
            '',
            self._generate_includes(),
            '',
            '/* ===== 属性表 (静态 .rodata) ===== */',
            '',
        ] + prop_arrays + [
            '/* ===== 依赖表 ===== */',
            '',
        ] + dep_arrays + [
            '/* ===== reg 分组表 ===== */',
            '',
        ] + reg_data_arrays + reg_arrays + [
            '/* ===== irq 表 ===== */',
            '',
        ] + irq_arrays + [
            '/* ===== 主节点表 ===== */',
            'static const struct device_node nodes[DEV_ID_COUNT] = {',
        ] + node_entries + [
            '};',
            '',
            'const struct device_node* board_node_get(device_id_t id) {',
            '    if ((int)id < 0 || (int)id >= DEV_ID_COUNT) return NULL;',
            '    return &nodes[id];',
            '}',
            '',
            'int board_dev_count(void) { return DEV_ID_COUNT; }',
            '',
            'device_id_t board_dev_find(const char* name) {',
            '    if (!name) return -1;',
            '    for (int i = 0; i < DEV_ID_COUNT; i++) {',
            '        if (strcmp(nodes[i].name, name) == 0)',
            '            return (device_id_t)i;',
            '    }',
            '    return -1;',
            '}',
            '',
            'device_id_t board_dev_find_by_compat(const char* compatible) {',
            '    if (!compatible) return -1;',
            '    for (int i = 0; i < DEV_ID_COUNT; i++) {',
            '        if (nodes[i].compatible[0] &&',
            '            strcmp(nodes[i].compatible, compatible) == 0)',
            '            return (device_id_t)i;',
            '    }',
            '    return -1;',
            '}',
            '',
            'device_id_t board_dev_find_by_label(const char* label) {',
            '    if (!label || !label[0]) return -1;',
            '    for (int i = 0; i < DEV_ID_COUNT; i++) {',
            '        if (nodes[i].label[0] &&',
            '            strcmp(nodes[i].label, label) == 0)',
            '            return (device_id_t)i;',
            '    }',
            '    return -1;',
            '}',
            '',
        ]
        self._write_if_changed(path, '\n'.join(lines))

    def _append_device_id_relation_table(
        self,
        lines: List[str],
        devs: List[DtsNode],
        table: Dict[int, List[int]],
        sym_prefix: str,
        func_name: str,
    ) -> None:
        dev_count = len(devs)
        counts = [len(table[i]) if i in table else 0 for i in range(dev_count)]
        offsets: List[int] = [0] * dev_count
        cumulative = 0
        for i in range(dev_count):
            offsets[i] = cumulative
            cumulative += counts[i]

        lines.append(f'static const device_id_t s_{sym_prefix}_data[] = {{')
        has_data = False
        for i in range(dev_count):
            if i in table:
                has_data = True
                for child_idx in table[i]:
                    lines.append(f'    DEV_ID_{self._snake_name(devs[child_idx].name)},')
        if not has_data:
            lines.append('    0,')
        lines += [
            '};',
            '',
            f'static const uint8_t s_{sym_prefix}_counts[DEV_ID_COUNT] = {{',
        ]
        for i in range(dev_count):
            lines.append(f'    [DEV_ID_{self._snake_name(devs[i].name)}] = {counts[i]},')
        lines += [
            '};',
            '',
            f'static const uint16_t s_{sym_prefix}_offset[DEV_ID_COUNT] = {{',
        ]
        for i in range(dev_count):
            lines.append(f'    [DEV_ID_{self._snake_name(devs[i].name)}] = {offsets[i]},')
        lines += [
            '};',
            '',
            f'const device_id_t* {func_name}(device_id_t id, int* count) {{',
            '    if ((int)id < 0 || (int)id >= DEV_ID_COUNT) { *count = 0; return NULL; }',
            f'    *count = s_{sym_prefix}_counts[id];',
            f'    return *count ? &s_{sym_prefix}_data[s_{sym_prefix}_offset[id]] : NULL;',
            '}',
        ]

    def _gen_board_probe_c(self) -> None:
        devs = self.compiler.device_list
        order = self.compiler.topological_sort()
        path = self.output_dir / 'board_probe.c'

        has_platform = False
        probe_externs: List[str] = []
        remove_externs: List[str] = []
        probe_extern_seen: Set[str] = set()
        remove_extern_seen: Set[str] = set()
        probe_array: List[str] = []
        remove_array: List[str] = []
        used_driver_srcs: Set[str] = set()

        for dev in devs:
            snake = self._snake_name(dev.name)
            if self.compiler.is_device_disabled(dev):
                probe_array.append(f'    [DEV_ID_{snake}] = NULL,')
                remove_array.append(f'    [DEV_ID_{snake}] = NULL,')
                continue

            compat = self.compiler.resolve_compatible(dev)
            if compat:
                if compat in self.compiler.driver_map:
                    p_fn, r_fn, drv_src = self.compiler.driver_map[compat]
                    if drv_src:
                        used_driver_srcs.add(drv_src)
                    if p_fn not in probe_extern_seen:
                        probe_extern_seen.add(p_fn)
                        probe_externs.append(f'extern mt_err_t {p_fn}(struct device* dev);')
                    if r_fn not in remove_extern_seen:
                        remove_extern_seen.add(r_fn)
                        remove_externs.append(f'extern mt_err_t {r_fn}(struct device* dev);')
                    probe_array.append(f'    [DEV_ID_{snake}] = {p_fn},')
                    remove_array.append(f'    [DEV_ID_{snake}] = {r_fn},')
                elif is_platform_node(dev):
                    has_platform = True
                    probe_array.append(f'    [DEV_ID_{snake}] = board_platform_probe,')
                    remove_array.append(f'    [DEV_ID_{snake}] = NULL,')
                else:
                    probe_array.append(f'    [DEV_ID_{snake}] = NULL,')
                    remove_array.append(f'    [DEV_ID_{snake}] = NULL,')
            else:
                probe_array.append(f'    [DEV_ID_{snake}] = NULL,')
                remove_array.append(f'    [DEV_ID_{snake}] = NULL,')

        order_entries = [f'    DEV_ID_{self._snake_name(devs[idx].name)},' for idx in order]

        lines: List[str] = [
            '#include "board_nodes.h"',
            '#include "board_devtable.h"',
            '#include "device.h"',
            '',
            '/* ===== probe 函数声明 ===== */',
        ] + probe_externs + [
            '',
            '/* ===== remove 函数声明 ===== */',
        ] + remove_externs

        if has_platform:
            lines += [
                '',
                'static mt_err_t board_platform_probe(struct device* dev) {',
                '    (void)dev;',
                '    return 0;',
                '}',
            ]

        lines += [
            '',
            'static const probe_fn_t probe_fns[DEV_ID_COUNT] = {',
        ] + probe_array + [
            '};',
            '',
            'static const remove_fn_t remove_fns[DEV_ID_COUNT] = {',
        ] + remove_array + [
            '};',
            '',
            'static const device_id_t probe_order[DEV_ID_COUNT] = {',
        ] + order_entries + [
            '};',
            '',
            'probe_fn_t board_probe_get_fn(device_id_t id) {',
            '    if ((int)id < 0 || (int)id >= DEV_ID_COUNT) return NULL;',
            '    return probe_fns[id];',
            '}',
            '',
            'remove_fn_t board_remove_get_fn(device_id_t id) {',
            '    if ((int)id < 0 || (int)id >= DEV_ID_COUNT) return NULL;',
            '    return remove_fns[id];',
            '}',
            '',
            'const device_id_t* board_probe_order(void) {',
            '    return probe_order;',
            '}',
            '',
            'int board_probe_order_count(void) {',
            '    return DEV_ID_COUNT;',
            '}',
            '',
        ]

        cascade = self.compiler.compute_cascade_tables()
        children = self.compiler.compute_direct_children_tables()
        self._append_device_id_relation_table(lines, devs, cascade, 'cascade', 'board_cascade_get')
        lines.append('')
        self._append_device_id_relation_table(lines, devs, children, 'children', 'board_children_get')
        lines.append('')
        lock_slots, _ = self._lock_slot_map()
        lines.append('/* ===== 运行时设备锁槽位表 (仅 okay + 非 direct + 有驱动) ===== */')
        lines.append('static const int16_t s_dev_lock_slot[DEV_ID_COUNT] = {')
        lines.append('    ' + ', '.join(str(v) for v in lock_slots) + ',')
        lines.append('};')
        lines.append('')
        lines.append('int board_dev_lock_slot(device_id_t id) {')
        lines.append('    if ((int)id < 0 || (int)id >= DEV_ID_COUNT) return -1;')
        lines.append('    return (int)s_dev_lock_slot[id];')
        lines.append('}')
        lines.append('')
        self._write_if_changed(path, '\n'.join(lines))

        # 同目录下可能存在多文件拆分的驱动实现 (如 st7789_cs.c + st7789_core.c), 统一纳入编译集；
        # 并沿 #include "..." 递归收集依赖到的内置 vfs/* 与 bus/* 源码 (使强弱/改名/外设驱动自动闭环)
        expanded_driver_srcs: Set[str] = set()
        scan_queue: List[Path] = []
        scanned_files: Set[Path] = set()
        for s in used_driver_srcs:
            src = Path(s).resolve()
            if src.suffix in ('.c', '.cc', '.cpp'):
                expanded_driver_srcs.add(src.as_posix())
            scan_queue.append(src)
            for sibling in sorted(src.parent.glob('*.c')):
                sib_res = sibling.resolve()
                expanded_driver_srcs.add(sib_res.as_posix())
                scan_queue.append(sib_res)
            for sibling_h in sorted(src.parent.glob('*.h')):
                scan_queue.append(sibling_h.resolve())

        mini_tree_root = Path(__file__).resolve().parents[3]
        vfs_bus_hdr_dirs: Dict[str, Path] = {}
        for sub in ('vfs', 'bus'):
            sub_dir = mini_tree_root / sub
            if sub_dir.is_dir():
                for hdr in sub_dir.glob('*/*.h'):
                    vfs_bus_hdr_dirs[hdr.name] = hdr.parent.resolve()

        inc_re = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)
        while scan_queue:
            cur = scan_queue.pop()
            if cur in scanned_files or not cur.is_file():
                continue
            scanned_files.add(cur)
            try:
                text = cur.read_text(encoding='utf-8', errors='ignore')
            except OSError:
                continue
            for m in inc_re.finditer(text):
                inc_name = Path(m.group(1)).name
                target_dir = vfs_bus_hdr_dirs.get(inc_name)
                if not target_dir:
                    continue
                for c_file in sorted(target_dir.glob('*.c')):
                    c_res = c_file.resolve()
                    expanded_driver_srcs.add(c_res.as_posix())
                    if c_res not in scanned_files:
                        scan_queue.append(c_res)
                for h_file in sorted(target_dir.glob('*.h')):
                    h_res = h_file.resolve()
                    if h_res not in scanned_files:
                        scan_queue.append(h_res)

        used_path = self.output_dir / 'dt_used_drivers.txt'
        used_lines = sorted(expanded_driver_srcs)
        self._write_if_changed(used_path, '\n'.join(used_lines) + ('\n' if used_lines else ''))

    def _gen_board_handles_h(self) -> None:
        path = self.output_dir / 'board_handles.h'
        lines: List[str] = [
            '#ifndef BOARD_HANDLES_H',
            '#define BOARD_HANDLES_H',
            '',
            '#include "board_nodes.h"',
            '',
        ]

        active_ids = self._active_node_ids()
        if self.compiler.chosen_map:
            active_chosen = [(k, n) for k, n in self.compiler.chosen_map.items()
                             if id(n) in active_ids]
            if active_chosen:
                lines.extend(('/* ===== chosen 设备 ===== */', '#ifndef BOARD_CHOSEN_DEFINED', '#define BOARD_CHOSEN_DEFINED'))
                for key, node in active_chosen:
                    lines.append(f'#define BOARD_CHOSEN_{self._snake_name(key)}   DEV_ID_{self._snake_name(node.name)}')
                lines.extend(('#endif', ''))

        if self.compiler.alias_map:
            active_alias = [(k, n) for k, n in self.compiler.alias_map.items()
                            if id(n) in active_ids]
            if active_alias:
                lines.append('/* ===== alias 引用 ===== */')
                for key, node in active_alias:
                    lines.append(f'#define BOARD_ALIAS_{self._snake_name(key)}     DEV_ID_{self._snake_name(node.name)}')
                lines.append('')

        lines.extend(('#endif /* BOARD_HANDLES_H */', ''))
        self._write_if_changed(path, '\n'.join(lines))

    def _gen_dt_config_h(self) -> None:
        devs = self.compiler.device_list
        path = self.output_dir / 'dt_config_gen.h'

        # 统计所有出现过的 compatible (含 disabled/被父节点禁用) 以及已注册驱动支持的
        # compatible: 即使计数为 0 也显式输出宏, 覆盖 board_define_*.h 的缺省值 1,
        # 确保 DTS 禁用节点后池容量真正归零并被裁剪。
        compat_counts: Dict[str, int] = {}
        for dev in self.compiler.all_devices:
            compat = self.compiler.resolve_compatible(dev)
            if compat:
                compat_counts.setdefault(compat, 0)
        for compat in devs:
            compat = self.compiler.resolve_compatible(compat)
            if compat:
                compat_counts[compat] = compat_counts.get(compat, 0) + 1
        for compat in self.compiler.driver_map:
            compat_counts.setdefault(compat, 0)

        def _compat_to_macro(c: str) -> str:
            return c.replace(',', '_').replace('-', '_').replace('.', '_').upper()

        lines: List[str] = [
            '#ifndef DT_CONFIG_GEN_H',
            '#define DT_CONFIG_GEN_H',
            '',
            '/* Auto-generated by dtc-lite.py — DO NOT EDIT */',
            '',
        ]

        for compat in sorted(compat_counts.keys()):
            lines.append(f'#define DTC_GEN_COUNT_{_compat_to_macro(compat)}  {compat_counts[compat]}')

        # 显式存在 /cpus/cpu@0 时必须填写真实主频；未声明 cpus 的占位板默认兜底 16MHz
        cpu_node: Optional[DtsNode] = next(
            (d for d in self.compiler.all_devices if d.path in ('/cpus/cpu@0', '/cpus/cpu@0/')), None
        )
        if cpu_node and not self.compiler.is_device_disabled(cpu_node):
            cf_prop = cpu_node.get_prop('clock-frequency')
            if cf_prop and cf_prop.ints and cf_prop.ints[0] != 0:
                lines.append(f'#define DTC_GEN_CPU_CLOCK_HZ  {cf_prop.ints[0]}')
            else:
                lines.append('#error "dt_config_gen.h: /cpus/cpu@0 clock-frequency 未配置(0), SysTick 需要真实 CPU 主频 (Hz)"')
        elif cpu_node:
            # cpu@0 显式存在但处于模板 disabled 状态时保持原有校验逻辑
            cf_prop = cpu_node.get_prop('clock-frequency')
            if cf_prop and cf_prop.ints and cf_prop.ints[0] != 0:
                lines.append(f'#define DTC_GEN_CPU_CLOCK_HZ  {cf_prop.ints[0]}')
            else:
                lines.append('#error "dt_config_gen.h: /cpus/cpu@0 clock-frequency 未配置(0), SysTick 需要真实 CPU 主频 (Hz)"')
        else:
            lines.append('#define DTC_GEN_CPU_CLOCK_HZ  16000000')

        tick_rate = 1000
        chosen_node = self.compiler.root.find_node_by_path('/chosen') if self.compiler.root else None
        if chosen_node:
            tr_prop = chosen_node.get_prop('tick-rate')
            if tr_prop and tr_prop.ints and tr_prop.ints[0] != 0:
                tick_rate = tr_prop.ints[0]
        lines.append(f'#define DTC_GEN_TICK_RATE_HZ  {tick_rate}')

        heap_size = 32768
        if chosen_node:
            hs_prop = chosen_node.get_prop('heap-size')
            if hs_prop and hs_prop.ints:
                heap_size = hs_prop.ints[0]
        lines.append(f'#define DTC_GEN_HEAP_SIZE  {heap_size}')

        for dev in devs:
            compat = self.compiler.resolve_compatible(dev)
            if not compat.endswith('-platform-cap'):
                continue
            prefix = _compat_to_macro(compat[:-len('-platform-cap')])
            for prop in dev.props:
                if prop.name in ('compatible', '#address-cells', '#size-cells', 'reg', 'status') or not prop.ints:
                    continue
                macro = f'DTC_GEN_{prefix}_{prop.name.replace("-", "_").upper()}'
                lines.append(f'#define {macro}  {prop.ints[0]}')

        tim_mode_mask = 0
        spi_dma_used = 0
        i2c_dma_used = 0
        uart_dma_used = 0
        adc_dma_used = 0
        dac_dma_used = 0
        for dev in devs:
            compat = self.compiler.resolve_compatible(dev)
            if compat == 'mt-tim':
                tm = dev.get_prop('tim-mode')
                if tm and tm.ints:
                    tim_mode_mask |= (1 << tm.ints[0])
            elif compat in ('mt-spi-master', 'mt-spi-slave'):
                if dev.get_prop('dma-tx-cfg') or dev.get_prop('dma-rx-cfg'):
                    spi_dma_used = 1
            elif compat in ('mt-i2c-master', 'mt-i2c-slave'):
                if dev.get_prop('dma-tx-cfg') or dev.get_prop('dma-rx-cfg'):
                    i2c_dma_used = 1
            elif compat == 'mt-uart':
                if dev.get_prop('dma-cfg'):
                    uart_dma_used = 1
            elif compat == 'mt-adc':
                dm = dev.get_prop('dma-mode')
                if (dm and dm.ints and dm.ints[0] > 0) or dev.get_prop('dma-cfg'):
                    adc_dma_used = 1
            elif compat == 'mt-dac':
                de = dev.get_prop('dma-enable')
                if (de and de.ints and de.ints[0] > 0) or dev.get_prop('dma-cfg'):
                    dac_dma_used = 1

        lines.append(f'#define DTC_GEN_TIM_MODE_MASK  0x{tim_mode_mask:X}u')
        lines.append(f'#define DTC_GEN_SPI_DMA_USED   {spi_dma_used}')
        lines.append(f'#define DTC_GEN_I2C_DMA_USED   {i2c_dma_used}')
        lines.append(f'#define DTC_GEN_UART_DMA_USED  {uart_dma_used}')
        lines.append(f'#define DTC_GEN_ADC_DMA_USED   {adc_dma_used}')
        lines.append(f'#define DTC_GEN_DAC_DMA_USED   {dac_dma_used}')

        lines.extend(('', '#endif /* DT_CONFIG_GEN_H */', ''))
        self._write_if_changed(path, '\n'.join(lines))
