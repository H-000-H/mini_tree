"""平台基础设施节点判定 — 识别无需绑定 VFS 业务驱动的控制器/总线节点."""

from __future__ import annotations

from .dts_ast import DtsNode

_PLATFORM_FLAG_PROPS = frozenset({
    'gpio-controller',
    'interrupt-controller',
    'mini-tree,platform',
})


def is_platform_node(dev: DtsNode) -> bool:
    """若节点属于控制器/CPU/总线容器等基础设施节点则返回 True."""
    for prop in dev.props:
        name = prop.name
        if name in _PLATFORM_FLAG_PROPS:
            return True
        if name.startswith('#') and name.endswith('-cells'):
            return True

    device_type = dev.get_prop('device_type')
    if device_type and device_type.strings and device_type.strings[0] == 'cpu':
        return True

    compat = dev.get_prop('compatible')
    if compat and 'simple-bus' in compat.strings:
        return True

    return False
