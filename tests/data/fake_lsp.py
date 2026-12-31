#!/usr/bin/env python3
# A deterministic stand-in for a Language Server: speaks just enough LSP for
# test_lsp.cpp — initialize, a diagnostic on every didOpen/didChange, fixed
# completion items and a fixed hover.
import json, sys

def read_message():
    length = None
    while True:
        line = sys.stdin.buffer.readline()
        if not line:
            return None
        line = line.strip()
        if not line:
            break
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":")[1])
    if length is None:
        return None
    return json.loads(sys.stdin.buffer.read(length))

def send(msg):
    body = json.dumps(msg).encode()
    sys.stdout.buffer.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    sys.stdout.buffer.flush()

def publish(uri, marker=""):
    send({"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics",
          "params": {"uri": uri, "diagnostics": [
              {"range": {"start": {"line": 0, "character": 6},
                         "end": {"line": 0, "character": 9}},
               "severity": 2, "message": "fake warning" + marker}]}})

while True:
    msg = read_message()
    if msg is None:
        break
    method = msg.get("method")
    if method == "initialize":
        if msg["params"]["rootUri"].endswith("/exit-before-ready"):
            sys.exit(1)
        send({"jsonrpc": "2.0", "id": msg["id"],
              "result": {"capabilities": {
                  "textDocumentSync": {"openClose": True, "change": 2},
                  "semanticTokensProvider": {"legend": {
                      "tokenTypes": ["parameter", "variable", "property"],
                      "tokenModifiers": ["declaration", "global"]},
                      "full": True}}}})
    elif method == "textDocument/didOpen":
        publish(msg["params"]["textDocument"]["uri"])
    elif method == "textDocument/didChange":
        # Mark incremental edits so the client test can see which path ran.
        changes = msg["params"]["contentChanges"]
        marker = "+range" if changes and "range" in changes[0] else ""
        publish(msg["params"]["textDocument"]["uri"], marker)
    elif method == "textDocument/completion":
        send({"jsonrpc": "2.0", "id": msg["id"], "result": {"isIncomplete": False,
              "items": [{"label": "fakeFunc", "detail": "from-lsp", "kind": 3,
                         "insertText": "fakeFunc($1)$0", "insertTextFormat": 2,
                         "sortText": "0001"},
                        {"label": "fakeVar", "insertText": "fakeVar", "kind": 6,
                         "sortText": "0002"}]}})
    elif method == "completionItem/resolve":
        item = dict(msg["params"])
        item["documentation"] = {"kind": "plaintext",
                                 "value": "docs for " + item.get("label", "?")}
        send({"jsonrpc": "2.0", "id": msg["id"], "result": item})
    elif method == "textDocument/definition":
        uri = msg["params"]["textDocument"]["uri"]
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
              {"uri": uri, "range": {"start": {"line": 4, "character": 9},
                                     "end": {"line": 4, "character": 12}}}]})
    elif method == "textDocument/references":
        uri = msg["params"]["textDocument"]["uri"]
        mk = lambda line: {"uri": uri, "range": {
            "start": {"line": line, "character": 0},
            "end": {"line": line, "character": 3}}}
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [mk(1), mk(7)]})
    elif method == "textDocument/rename":
        uri = msg["params"]["textDocument"]["uri"]
        new = msg["params"]["newName"]
        mk = lambda line: {"range": {"start": {"line": line, "character": 6},
                                     "end": {"line": line, "character": 7}},
                           "newText": new}
        send({"jsonrpc": "2.0", "id": msg["id"], "result": {
              "changes": {uri: [mk(0), mk(2)]}}})
    elif method == "textDocument/signatureHelp":
        send({"jsonrpc": "2.0", "id": msg["id"], "result": {
              "signatures": [{"label": "fakeFunc(alpha, beta)",
                              "documentation": "does fake things",
                              "parameters": [{"label": [9, 14]},
                                             {"label": "beta"}]}],
              "activeSignature": 0, "activeParameter": 1}})
    elif method == "textDocument/documentSymbol":
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
              {"name": "OnEvent", "kind": 12,
               "range": {"start": {"line": 2, "character": 0},
                         "end": {"line": 9, "character": 3}},
               "selectionRange": {"start": {"line": 2, "character": 9},
                                  "end": {"line": 2, "character": 16}},
               "children": [
                   {"name": "count", "kind": 13,
                    "range": {"start": {"line": 3, "character": 0},
                              "end": {"line": 3, "character": 10}},
                    "selectionRange": {"start": {"line": 3, "character": 6},
                                       "end": {"line": 3, "character": 11}}}]}]})
    elif method == "textDocument/hover":
        send({"jsonrpc": "2.0", "id": msg["id"], "result": {
              "contents": {"kind": "plaintext", "value": "fake hover text"}}})
    elif method == "textDocument/inlayHint":
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
              {"position": {"line": 0, "character": 8}, "kind": 2,
               "label": "name:"},
              {"position": {"line": 0, "character": 14}, "kind": 1,
               "label": [{"value": "→ "}, {"value": "WidgetSafe"}]}]})
    elif method == "textDocument/documentHighlight":
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
              {"range": {"start": {"line": 0, "character": 6},
                         "end": {"line": 0, "character": 7}}, "kind": 1},
              {"range": {"start": {"line": 3, "character": 2},
                         "end": {"line": 3, "character": 3}}, "kind": 2}]})
    elif method == "textDocument/semanticTokens/full":
        # local x (param at 0:6 len 1), global G (var at 1:0 len 1, bit 2),
        # property p (2:4 len 1).
        send({"jsonrpc": "2.0", "id": msg["id"], "result": {
              "data": [0, 6, 1, 0, 0,
                       1, 0, 1, 1, 2,
                       1, 4, 1, 2, 0]}})
    elif method in ("textDocument/formatting", "textDocument/rangeFormatting"):
        marker = "range" if "range" in msg["params"] else "full"
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
              {"range": {"start": {"line": 0, "character": 0},
                         "end": {"line": 0, "character": 0}},
               "newText": "-- " + marker + "\n"}]})
    elif method == "textDocument/codeAction":
        uri = msg["params"]["textDocument"]["uri"]
        # Line 1 has fixes, every other line has none: that is what the
        # editor's gutter bulb asks about, one line at a time.
        if msg["params"]["range"]["start"]["line"] != 0:
            send({"jsonrpc": "2.0", "id": msg["id"], "result": []})
            continue
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
              {"title": "Fix it", "kind": "quickfix", "isPreferred": True,
               "edit": {"changes": {uri: [
                   {"range": {"start": {"line": 0, "character": 0},
                              "end": {"line": 0, "character": 0}},
                    "newText": "-- fixed\n"}]}}},
              {"title": "Run command", "command": "fake.command",
               "arguments": [uri]}]})
    elif method == "workspace/executeCommand":
        if msg["params"]["command"] == "fake.exit":
            sys.exit(1)
        send({"jsonrpc": "2.0", "id": msg["id"], "result": None})
        uri = msg["params"]["arguments"][0]
        send({"jsonrpc": "2.0", "id": "srv-1", "method": "workspace/applyEdit",
              "params": {"edit": {"changes": {uri: [
                  {"range": {"start": {"line": 1, "character": 0},
                             "end": {"line": 1, "character": 0}},
                   "newText": "-- by command\n"}]}}}})
    elif method == "exit":
        break
    elif "id" in msg and method is not None:
        send({"jsonrpc": "2.0", "id": msg["id"], "result": None})
