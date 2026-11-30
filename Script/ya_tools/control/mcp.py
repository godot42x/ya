#!/usr/bin/env python3
"""MCP bridge + remote-exec client for a running engine's automation channel.

Speaks MCP (JSON-RPC 2.0 over stdio) on stdin/stdout and forwards every tool call to
the engine through the shared client in `ya_tools.control` -- the same client the CLI
and the drivers use. This module owns the protocol shape, not the transport.

Two entry points:

    # MCP server mode (Claude Desktop / Cursor / a custom client):
    uv run --python 3.12 python -m ya_tools.control.mcp --port 8123

    # Direct remote-exec mode, no MCP involved:
    uv run --python 3.12 python -m ya_tools.control.mcp --port 8123 --call game.ui.query '{"entry": "TitleMenu"}'
    uv run --python 3.12 python -m ya_tools.control.mcp --port 8123 --raw --call capture_screenshot '{"path": "/tmp/a.png"}'

**Scope of the MCP tool surface.** The catalog is built from the engine's
`list_commands`, so it lists registered *script commands* (plus `eval_js`) and nothing
else. Native automation methods are dispatched by name on the same channel but the
engine publishes no list of them, so they are not tools here. That is a documented
boundary, not a fallback: asking for a native method by name fails with the engine's
own "unknown script api" and points at `./ya control call --method`.
"""

from __future__ import annotations

import argparse
import json
import os
import sys

from ya_tools.control import RpcClient, RpcError

EVAL_JS = "eval_js"

SCOPE_NOTE = (
    "This server exposes registered script commands only (plus eval_js). Native "
    "automation methods -- capture_screenshot, set_editor_camera, set_render_pipeline, "
    "quit, ... -- are not part of this tool catalog; call one with "
    "`./ya control call --method <method> '<json>'`."
)


def _text_result(value) -> dict:
    return {
        "content": [{"type": "text", "text": json.dumps(value, ensure_ascii=False)}],
        "isError": False,
    }


def _error_result(message: str) -> dict:
    return {"content": [{"type": "text", "text": message}], "isError": True}


def _mcp_response(request_id, result=None, error=None) -> dict:
    response = {"jsonrpc": "2.0", "id": request_id}
    if error is not None:
        response["error"] = {"code": error[0], "message": error[1]}
    else:
        response["result"] = result if result is not None else {}
    return response


# Above this many commands one MCP tool per command stops helping: the client has to
# read every descriptor before it can pick one. The catalog then becomes three tools
# that find, describe and run a command by name.
DIRECT_TOOL_LIMIT = int(os.environ.get("YA_MCP_DIRECT_TOOL_LIMIT", "64"))
FIND_COMMANDS = "find_commands"
DESCRIBE_COMMAND = "describe_command"
RUN_COMMAND = "run_command"


def command_tools(client: RpcClient,
                  direct_limit: int = DIRECT_TOOL_LIMIT) -> tuple[list[dict], dict[str, str]]:
    """MCP tool descriptors for the engine's script commands, plus the name map."""
    commands = [command for command in client.list_commands() if command.get("name")]
    if len(commands) > direct_limit:
        return catalog_tools(len(commands))

    tools: list[dict] = []
    mcp_name_to_command: dict[str, str] = {}
    for command in commands:
        name = command.get("name", "")
        if not name:
            continue
        mcp_name = name.replace(".", "_")
        mcp_name_to_command[mcp_name] = name
        arguments = command.get("args") or {}
        properties = {}
        for key, spec in arguments.items():
            properties[key] = ({"type": spec.get("type", "string")}
                               if isinstance(spec, dict) else {"type": "string"})
        tools.append({
            "name": mcp_name,
            "description": (command.get("doc", "") +
                            f"\n\nEngine script command: `{name}` (params: {json.dumps(arguments)})"
                            f"\n{SCOPE_NOTE}"),
            "inputSchema": {"type": "object", "properties": properties, "required": []},
        })

    tools.append(eval_js_tool())
    mcp_name_to_command[EVAL_JS] = EVAL_JS
    return tools, mcp_name_to_command


def eval_js_tool() -> dict:
    return {
        "name": EVAL_JS,
        "description": (
            "Evaluates a JavaScript snippet inside the engine's embedded quickjs runtime "
            "and returns the last expression's value as JSON. "
            "Use ya.entity/ya.scene/ya.<library> objects to manipulate the engine. "
            "Engine objects expose their reflected fields (leading '_' dropped) and methods "
            "whose types are bool/number/string/vec2-4/enum/engine object; an entity also has "
            "get/has/add/remove(typeName) and getTransform()-style accessors. "
            "Read or write other component fields with ya.component.get/set."
        ),
        "inputSchema": {"type": "object",
                        "properties": {"source": {"type": "string"}},
                        "required": ["source"]},
    }


def catalog_tools(command_count: int) -> tuple[list[dict], dict[str, str]]:
    """The large-catalog form: search, describe and run, instead of one tool each."""
    tools = [
        {
            "name": FIND_COMMANDS,
            "description": (f"Searches the engine's {command_count} script commands. Returns "
                            "[{name, doc}] whose name or doc contains every word of `query`; "
                            "an empty query lists the namespaces with their command counts."),
            "inputSchema": {"type": "object",
                            "properties": {"query": {"type": "string"}},
                            "required": []},
        },
        {
            "name": DESCRIBE_COMMAND,
            "description": "Returns one script command's {name, doc, args} argument schema.",
            "inputSchema": {"type": "object",
                            "properties": {"name": {"type": "string"}},
                            "required": ["name"]},
        },
        {
            "name": RUN_COMMAND,
            "description": ("Runs a script command by its dotted name (from find_commands) "
                            f"with `args` as its JSON arguments.\n{SCOPE_NOTE}"),
            "inputSchema": {"type": "object",
                            "properties": {"name": {"type": "string"},
                                           "args": {"type": "object"}},
                            "required": ["name"]},
        },
        eval_js_tool(),
    ]
    return tools, {tool["name"]: tool["name"] for tool in tools}


def find_commands(commands: list[dict], query: str) -> list[dict]:
    words = [word.lower() for word in query.split()]
    if not words:
        namespaces: dict[str, int] = {}
        for command in commands:
            namespace = command["name"].rsplit(".", 1)[0] if "." in command["name"] else command["name"]
            namespaces[namespace] = namespaces.get(namespace, 0) + 1
        return [{"namespace": name, "commands": count} for name, count in sorted(namespaces.items())]
    hits = []
    for command in commands:
        text = (command["name"] + " " + command.get("doc", "")).lower()
        if all(word in text for word in words):
            hits.append({"name": command["name"], "doc": command.get("doc", "")})
    return sorted(hits, key=lambda hit: hit["name"])


def describe_command(commands: list[dict], name: str) -> dict:
    for command in commands:
        if command["name"] == name:
            return {"name": name, "doc": command.get("doc", ""), "args": command.get("args") or {}}
    raise RuntimeError(f"unknown script command: {name} (use {FIND_COMMANDS})")


def call_tool(client: RpcClient, command_name: str, arguments: dict):
    if command_name == EVAL_JS:
        return client.eval_js(arguments.get("source", ""))
    if command_name == FIND_COMMANDS:
        return find_commands(client.list_commands(), arguments.get("query", ""))
    if command_name == DESCRIBE_COMMAND:
        return describe_command(client.list_commands(), arguments.get("name", ""))
    if command_name == RUN_COMMAND:
        return client.command(arguments.get("name", ""), arguments.get("args") or {})
    return client.command(command_name, arguments)


def run_mcp_server(client: RpcClient) -> None:
    """MCP stdio server: newline-delimited JSON-RPC 2.0 on stdin/stdout."""
    server_info = {"name": "ya-engine-mcp", "version": "0.1.0"}
    mcp_name_to_command: dict[str, str] = {}

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            # MCP has no error channel for unparseable frames; drop them.
            continue

        method = message.get("method")
        request_id = message.get("id")
        is_notification = request_id is None
        response = None

        try:
            if method == "initialize":
                response = _mcp_response(request_id, {
                    "protocolVersion": "2024-11-05",
                    "capabilities": {"tools": {"listChanged": False}},
                    "serverInfo": server_info,
                })
            elif method in ("notifications/initialized", "notifications/cancelled"):
                continue
            elif method == "ping":
                response = _mcp_response(request_id, {})
            elif method == "tools/list":
                tools, mcp_name_to_command = command_tools(client)
                response = _mcp_response(request_id, {"tools": tools})
            elif method == "tools/call":
                params = message.get("params") or {}
                try:
                    requested = params.get("name", "")
                    command_name = mcp_name_to_command.get(requested)
                    if command_name is None:
                        raise RuntimeError(f"unknown tool: {requested}. {SCOPE_NOTE}")
                    result = call_tool(client, command_name, params.get("arguments") or {})
                    response = _mcp_response(request_id, _text_result(result))
                except (RpcError, OSError, json.JSONDecodeError, RuntimeError) as exc:
                    response = _mcp_response(request_id, _error_result(str(exc)))
            else:
                response = _mcp_response(request_id, error=(-32601, f"Method not found: {method}"))
        except (RpcError, OSError) as exc:
            response = _mcp_response(request_id, _error_result(str(exc)))

        if not is_notification and response is not None:
            sys.stdout.write(json.dumps(response, ensure_ascii=False) + "\n")
            sys.stdout.flush()


def main() -> int:
    parser = argparse.ArgumentParser(description="MCP bridge + remote-exec client for a live engine.")
    parser.add_argument("--host", default="127.0.0.1", help="engine automation server host")
    parser.add_argument("--port", type=int, required=True, help="engine automation control port")
    parser.add_argument("--call", nargs=2, metavar=("NAME", "ARGS_JSON"),
                        help="remote-exec mode: NAME ARGS_JSON, print the result JSON and exit")
    parser.add_argument("--raw", action="store_true",
                        help="with --call: NAME is an automation method "
                             "(capture_screenshot, set_editor_camera, ...) instead of a script command")
    args = parser.parse_args()

    client = RpcClient(args.port, host=args.host)

    if args.call:
        name, args_json = args.call
        try:
            request_args = json.loads(args_json) if args_json else {}
        except json.JSONDecodeError as exc:
            print(f"error: arguments are not JSON: {exc}", file=sys.stderr)
            return 2
        try:
            if args.raw:
                # The name *is* the automation method: send it as-is so the engine's own
                # parameter checking and error text reach the caller.
                result = client.method(name, request_args)
            elif name == EVAL_JS:
                result = client.eval_js(request_args.get("source", ""))
            else:
                result = client.command(name, request_args)
        except (RpcError, OSError, json.JSONDecodeError) as exc:
            # A remote failure is the caller's answer, not a crash: one line, the
            # engine's own message, non-zero exit.
            print(f"error: {exc}", file=sys.stderr)
            return 1
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0

    run_mcp_server(client)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
