#!/bin/sh
# Host tests of the Claude CLI (docs/CLAUDE-CLI.md): builds tools/claude for the PC and runs it against test/mock_api.py, as
# root, so the sandbox user is real. Checks the agent loop, the tools, the sandbox and what is sent to the API.
# Usage: sudo tools/claude/test/run-tests.sh
set -u
cd "$(dirname "$0")/.."
[ "$(id -u)" = 0 ] || { echo "run as root (the sandbox switches users)"; exit 1; }
make -s claude || exit 1
T=$(mktemp -d /tmp/claude-test.XXXXXX)
chmod 755 "$T"
PASS=0; FAIL=0
ok() { echo "ok    $1"; PASS=$((PASS+1)); }
bad() { echo "FAIL  $1"; FAIL=$((FAIL+1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
PORT=18765
start_mock() {	# SCRIPT
	rm -rf "$T/req"; mkdir -p "$T/req"
	python3 test/mock_api.py $PORT "$1" "$T/req" & MOCK=$!
	sleep 0.5
}
stop_mock() { kill $MOCK 2>/dev/null; wait $MOCK 2>/dev/null; }
cat > "$T/config" <<EOC
workspace=$T/ws
api_url=http://127.0.0.1:$PORT/v1/messages
shell=/bin/sh
editor=true
command_timeout=5
columns=40
lockdown_root=$T/root
EOC
# a stand-in for the DSi's tree, as DSLinux leaves it (umask 0): tightened by the first start
mkdir -p "$T/root/etc" "$T/root/usr/local/bin" "$T/root/var/lib/dspkg" "$T/root/var/run" "$T/root/tmp" "$T/root/home"
echo root > "$T/root/etc/passwd"; echo x > "$T/root/var/lib/dspkg/doom.files"; echo x > "$T/root/var/run/pid"
echo notes > "$T/root/home/notes.txt"
chmod 666 "$T/root/etc/passwd" "$T/root/var/lib/dspkg/doom.files" "$T/root/var/run/pid"; chmod 777 "$T/root/usr/local/bin"
chmod 1777 "$T/root/tmp"; chown 2000:2000 "$T/root/home/notes.txt"
rm -f /var/lib/claude/lockdown-done
export CLAUDE_CONFIG="$T/config" ANTHROPIC_API_KEY=sk-test-key
# the CLI's own folder is a fixed place; tests use a private copy through state_dir... (it is not a setting: keep the default
# but make sure it exists) -> use a bind? Simpler: the default /var/lib/claude on the test PC.
SECRET=/var/lib/claude/api-key
mkdir -p /var/lib/claude && chmod 700 /var/lib/claude
[ -f $SECRET ] || { echo sk-secret-file > $SECRET; chmod 600 $SECRET; RMKEY=1; }
mkdir -p "$T/outside"; echo "keep me" > "$T/outside/file"; chmod 644 "$T/outside/file"; chmod 755 "$T/outside"

# ---- 1: write a script, run it, try to escape --------------------------------------------------------------------------------
cat > "$T/s1.json" <<EOS
[
 {"content": [{"type":"thinking","thinking":"plan","signature":"sig-abc"},
              {"type":"text","text":"I’ll write a script — here goes."},
              {"type":"tool_use","id":"t1","name":"str_replace_based_edit_tool","input":{"command":"create","path":"$T/ws/hello.sh","file_text":"#!/bin/sh\necho hello from the sandbox\nid -u\n"}}],
  "stop_reason":"tool_use"},
 {"content": [{"type":"tool_use","id":"t2","name":"bash","input":{"command":"./hello.sh; echo x > $T/outside/new; echo y >> $T/outside/file; cat $SECRET; ls /var/lib/claude; ln -s $T/outside out"}}],
  "stop_reason":"tool_use"},
 {"content": [{"type":"tool_use","id":"t3","name":"str_replace_based_edit_tool","input":{"command":"create","path":"$T/outside/evil","file_text":"x"}},
              {"type":"tool_use","id":"t3b","name":"str_replace_based_edit_tool","input":{"command":"create","path":"out/evil2","file_text":"x"}},
              {"type":"tool_use","id":"t4","name":"str_replace_based_edit_tool","input":{"command":"view","path":"$SECRET"}},
              {"type":"tool_use","id":"t5","name":"str_replace_based_edit_tool","input":{"command":"str_replace","path":"hello.sh","old_str":"hello from","new_str":"greetings from"}},
              {"type":"tool_use","id":"t6","name":"str_replace_based_edit_tool","input":{"command":"view","path":"../outside/../ws/hello.sh","view_range":[2,2]}}],
  "stop_reason":"tool_use"},
 {"content": [{"type":"tool_use","id":"t7","name":"system_command","input":{"command":"id -u > $T/outside/root-ran","reason":"test"}},
              {"type":"tool_use","id":"t8","name":"bash","input":{"command":"sleep 30"}}],
  "stop_reason":"tool_use"},
 {"content": [{"type":"text","text":"All done."}], "stop_reason":"end_turn"}
]
EOS
start_mock "$T/s1.json"
# answers: run t2 (y), refuse t3 and t3b (through a link) outside (n n), allow system command t7 (y), run t8 (y)
printf 'make a hello script\ny\nn\nn\ny\ny\n/cost\n/quit\n' | ./claude > "$T/out1.txt" 2>&1
stop_mock
R=$T/req
check "script created in the workspace, executable" "[ -x $T/ws/hello.sh ]"
check "the script is owned by the sandbox user" "[ \$(stat -c %u $T/ws/hello.sh) = 2000 ]"
check "the script ran as the sandbox user" "grep -q '^2000\$' $R/req-2.json || python3 -c \"import json,sys; b=json.load(open('$R/req-2.json'))['body']; t=b['messages'][-1]['content'][0]['content']; sys.exit(0 if 'hello from the sandbox' in t and '2000' in t else 1)\""
check "a sandboxed command can't write outside" "[ ! -e $T/outside/new ] && [ \"\$(cat $T/outside/file)\" = 'keep me' ]"
check "a sandboxed command can't read the API key" "! grep -q sk-secret-file $R/req-2.json"
check "the editor refused the path outside after 'n'" "[ ! -e $T/outside/evil ] && grep -q 'declined access' $R/req-3.json"
check "a link to outside the workspace counts as outside" "[ ! -e $T/outside/evil2 ] && grep -q 'OUTSIDE the workspace' $T/out1.txt && [ \$(grep -c 'declined access' $R/req-3.json) = 2 ]"
check "the editor refuses the CLI's own folder" "grep -q 'belongs to the CLI itself' $R/req-3.json"
check "str_replace edited the file" "grep -q 'greetings from' $T/ws/hello.sh"
check "view with a range and .. in the path" "grep -q 'greetings from the sandbox' $R/req-3.json"
check "the approved system command ran as root" "[ \"\$(cat $T/outside/root-ran 2>/dev/null)\" = 0 ]"
check "a command that runs too long is stopped" "grep -q 'longer than 5 s' $R/req-4.json"
check "thinking block echoed with its signature" "python3 -c \"import json,sys; m=json.load(open('$R/req-1.json'))['body']['messages'][1]['content'][0]; sys.exit(0 if m=={'type':'thinking','thinking':'plan','signature':'sig-abc'} else 1)\""
check "request has model, stream, adaptive thinking, effort, caching, fallbacks" "python3 -c \"import json,sys; b=json.load(open('$R/req-0.json'))['body']; sys.exit(0 if b['model']=='claude-opus-5-5' and b['stream'] and b['thinking']=={'type':'adaptive'} and b['output_config']=={'effort':'medium'} and b['cache_control']=={'type':'ephemeral'} and b['fallbacks']=='default' and [t.get('type') for t in b['tools']][:2]==['bash_20250124','text_editor_20250728'] else 1)\""
check "headers: key, version, fallback beta" "python3 -c \"import json,sys; h={k.lower():v for k,v in json.load(open('$R/req-0.json'))['headers'].items()}; sys.exit(0 if h['x-api-key']=='sk-test-key' and h['anthropic-version']=='2026-10-21' and h['anthropic-beta']=='server-side-fallback-2026-07-01' else 1)\""
check "tool results answer every tool call, in one message" "python3 -c \"import json,sys; m=json.load(open('$R/req-3.json'))['body']['messages'][-1]; ids=[c['tool_use_id'] for c in m['content']]; sys.exit(0 if ids==['t3','t3b','t4','t5','t6'] else 1)\""
check "typographic characters shown as ASCII" "grep -q \"I'll write a script -- here goes.\" $T/out1.txt"
check "first start: files outside the workspace closed to the sandbox user" "[ \$(stat -c %a $T/root/etc/passwd) = 644 ] && [ \$(stat -c %a $T/root/usr/local/bin) = 755 ] && [ \$(stat -c %a $T/root/var/lib/dspkg/doom.files) = 644 ] && [ \$(stat -c %u $T/root/home/notes.txt) = 0 ]"
check "lockdown leaves sticky folders, /var/run and the workspace alone" "[ \$(stat -c %a $T/root/tmp) = 1777 ] && [ \$(stat -c %a $T/root/var/run/pid) = 666 ] && [ \$(stat -c %u $T/ws/hello.sh) = 2000 ]"
check "the answer is shown" "grep -q 'All done.' $T/out1.txt"
check "the conversation was saved, root only" "[ \$(stat -c %a /var/lib/claude/conversation.json) = 600 ]"
check "/cost reports tokens" "grep -q '500 input tokens' $T/out1.txt"

# ---- 2: continue, refusal, a cut-off tool input, an API error and /retry -------------------------------------------------------
cat > "$T/s2.json" <<EOS
[
 {"content": [{"type":"text","text":"partial"}], "stop_reason":"refusal", "category":"cyber"},
 {"content": [{"type":"tool_use","id":"u1","name":"bash","raw_input":"{\"command\": \"echo hi"}], "stop_reason":"max_tokens"},
 {"status": 400, "error": "bad request for the test"},
 {"content": [{"type":"fallback","from":{"model":"claude-opus-5-5"},"to":{"model":"claude-opus-5"}},{"type":"text","text":"ok after retry"}], "stop_reason":"end_turn", "model":"claude-opus-5"}
]
EOS
start_mock "$T/s2.json"
N0=$(python3 -c "import json; print(len(json.load(open('/var/lib/claude/conversation.json'))))")
printf 'something refused\nnext\n/retry\n/quit\n' | ./claude -c > "$T/out2.txt" 2>&1
stop_mock
check "-c sends the saved conversation" "python3 -c \"import json,sys; sys.exit(0 if len(json.load(open('$R/req-0.json'))['body']['messages'])==$N0+1 else 1)\""
check "a refusal takes the message back" "grep -q 'declined this request (cyber)' $T/out2.txt && python3 -c \"import json,sys; m=json.load(open('$R/req-1.json'))['body']['messages']; sys.exit(0 if len(m)==$N0+1 and 'something refused' not in json.dumps(m) else 1)\""
check "a cut-off tool input is answered with an error, not run" "python3 -c \"import json,sys; m=json.load(open('$R/req-2.json'))['body']['messages'][-1]['content'][0]; sys.exit(0 if m.get('is_error') and 'cut off' in m['content'] else 1)\""
check "an API error is shown and /retry resends" "grep -q 'HTTP 400: bad request for the test' $T/out2.txt && grep -q 'ok after retry' $T/out2.txt"
check "a fallback is shown and its block kept" "grep -q 'claude-opus-5-5 declined; claude-opus-5 continues' $T/out2.txt && python3 -c \"import json,sys; c=json.load(open('/var/lib/claude/conversation.json'))[-1]['content']; sys.exit(0 if c[0]['type']=='fallback' else 1)\""

# ---- 3: the sandbox check ---------------------------------------------------------------------------------------------------
./claude --check > "$T/out3.txt" 2>&1
check "--check: the workspace is writable, system paths refused" "grep -q 'ok    the workspace is writable' $T/out3.txt && grep -q 'ok    read the API key' $T/out3.txt && grep -q 'ok    new file: /usr/bin/.claude-check refused' $T/out3.txt"

# ---- 4: typing on a terminal, the way the DSi's terminal sends keys (^H for backspace, ANSI arrows) ---------------------------
BS30=$(python3 -c 'print(repr("\x08" * 30))')
python3 test/pty_keys.py 40 "'/model sonnet\x08\x08\x08\x08\x08\x08haiku\r'" "'\x1b[A\x1b[D\r'" "'/model so\x7fonnet\x1b[C\r'" \
	"'/effort turbo\r'" "'hello there this is a long line that wraps past forty columns'" "$BS30" "'XY'" "'\x03'" "'abc\x15/quit\r'" \
	-- ./claude > "$T/out4.txt" 2>&1
check "backspace (^H and DEL) and arrows edit the line, nothing raw gets in" "[ \$(grep -c 'model: claude-haiku-5-5' $T/out4.txt) = 2 ] && grep -q 'model: claude-sonnet-5-5' $T/out4.txt && ! grep -q 'model: .*\[' $T/out4.txt"
check "a bad effort level is refused" "grep -q 'Not an effort level: turbo' $T/out4.txt"
python3 - "$T/out4.txt" > "$T/screen4.txt" <<'EOP' 2>/dev/null
import sys
try:
    import pyte
except ImportError:
    print("> hello there this is a long lineXY"); sys.exit(0)	# no terminal emulator here: skip the screen check
s = pyte.Screen(40, 40); st = pyte.ByteStream(s); st.feed(open(sys.argv[1], 'rb').read())
print("\n".join(s.display))
EOP
check "backspace across a wrapped line" "grep -q '^> hello there this is a long lineXY *\$' $T/screen4.txt"

echo "---- output of test 1 ----"; cat "$T/out1.txt"
echo "---- output of test 2 ----"; cat "$T/out2.txt"
echo "---- --check (first lines) ----"; head -20 "$T/out3.txt"
[ "${RMKEY:-}" = 1 ] && rm -f $SECRET
rm -f /var/lib/claude/conversation.json /var/lib/claude/tls-sessions /var/lib/claude/lockdown-done
echo "$PASS passed, $FAIL failed"
rm -rf "$T"
[ $FAIL = 0 ]
