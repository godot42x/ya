"""The engine control plane as a library: one RPC client, one instance directory,
one session owner.

`./ya control` (human CLI), `ya_tools.control.mcp` (MCP adapter) and the automation
drivers are all consumers of this package. They keep their own job -- argument
parsing, the MCP protocol, a game's business assertions -- and borrow transport,
port selection, instance discovery and lifecycle from here.
"""

from .instances import (
    INSTANCE_DIR_NAME,
    MODE_EDITOR,
    MODE_GAME,
    Instance,
    describe_many,
    instance_directory,
    is_process_alive,
    read_records,
    select,
)
from .launch import (
    EngineLaunch,
    build_lease,
    build_package,
    default_launch,
    engine_environment,
    launch_command,
    reading_lease,
    runtime_binary,
    workspace_root,
)
from .ports import free_tcp_port, pick as pick_port
from .rpc import DEFAULT_TIMEOUT_S, RpcClient, RpcError, RpcTimeout, connect, exchange
from .session import (
    DEFAULT_LIFETIME_S,
    DEFAULT_STARTUP_TIMEOUT_S,
    ProcessOps,
    Session,
    SessionError,
    StopOutcome,
    StopReport,
    attach,
    instance_exit_status,
    start,
    stop_instance,
    stop_matching,
    tail_log,
    wait_for_own_record,
)

__all__ = [
    "DEFAULT_LIFETIME_S",
    "DEFAULT_STARTUP_TIMEOUT_S",
    "DEFAULT_TIMEOUT_S",
    "EngineLaunch",
    "INSTANCE_DIR_NAME",
    "Instance",
    "MODE_EDITOR",
    "MODE_GAME",
    "ProcessOps",
    "RpcClient",
    "RpcError",
    "RpcTimeout",
    "Session",
    "SessionError",
    "StopOutcome",
    "StopReport",
    "attach",
    "connect",
    "default_launch",
    "describe_many",
    "engine_environment",
    "exchange",
    "free_tcp_port",
    "instance_directory",
    "instance_exit_status",
    "is_process_alive",
    "build_lease",
    "build_package",
    "launch_command",
    "pick_port",
    "read_records",
    "reading_lease",
    "runtime_binary",
    "select",
    "start",
    "stop_instance",
    "stop_matching",
    "tail_log",
    "wait_for_own_record",
    "workspace_root",
]
