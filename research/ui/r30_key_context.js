// Use a fresh local Shell or loopback Telnet profile in a disposable hosted VM.
if (!hostedCI) throw Error('key-context requires disposable hosted VM');
const shellPeer = typeof localShell !== 'undefined' && localShell;
const chords = [
    ['ctrl-v', 86, CTRL, '\x16', 'TF-V'],
    ['shift-insert', 0x1000006, SHIFT, '', 'TF-INSERT'],
    ['ctrl-shift-v', 86, CTRL | SHIFT, '\x16', 'TF-SHIFT'],
    ['ctrl-insert', 0x1000006, CTRL, '', 'TF-BEFORE'],
    ['shift-delete', 0x1000007, SHIFT, '\x7f', 'TF-BEFORE'],
    ['ctrl-shift-c', 67, CTRL | SHIFT, '\x03', 'TF-BEFORE'],
];
let index = 0;
function guardTerminal() {
    if (!modalWidget().isNull() || !focused().equals(editor)) throw Error('terminal focus changed');
}
function selectCopyLine() {
    const prefix = shellPeer ? 'BETA ' : 'TF-UNICODE:';
    const count = Math.min(96, JSON.parse(textState()).lines);
    const selected = evalText(
        '(function(){var t=window.activeText;for(var i=0;i<' + count + ';i++){' +
        'if(t.lineText(i).indexOf(' + JSON.stringify(prefix) + ')===0){t.gotoPosition(t.lineStart(i)+1);' +
        't.selectLine();return t.selectionText();}}return "";})()');
    if (selected !== prefix + '中文 e\u0301\n') throw Error('unexpected line selection');
}
send({kind:'probe_ready', station_isolated:true, scenario:'key-context'});
Interceptor.attach(user.getExportByName('DispatchMessageW'), {onEnter() {
    if (busy || finished || Process.getCurrentThreadId() !== uiThread || Date.now() < due) return;
    busy = true;
    try {
        if (wind.base.add(0xc29394).readU8() !== 0) throw Error('first run guard');
        if (Date.now() - started > __SCENARIO_TIMEOUT_MS__) throw Error('scenario timeout');
        if (stage === 0) {
            if (!ready('ui')) return;
            resize(main, 1360, 860);
        } else if (stage === 1) {
            scan();
            expandAll(tree);
            focus(tree, 7);
            key(tree, 0x1000011);
        } else if (stage === 2) {
            key(tree, 0x1000004);
        } else if (stage === 3) {
            if (!ready(shellPeer ? 'shell' : 'vt')) return;
            focus(editor, 7);
        } else if (stage === 4) {
            guardTerminal();
            if (index >= 3) selectCopyLine();
            writeClipboard(chords[index][4]);
        } else if (stage === 5) {
            guardTerminal();
            const [, code, mods, text, seed] = chords[index];
            if (rawClipboard() !== seed) throw Error('unexpected clipboard seed');
            key(editor, code, mods, text);
        } else if (stage === 6) {
            guardTerminal();
            send({kind:'shortcut', id:chords[index][0], clipboard:rawClipboard()});
            key(editor, 124, 0, '|');
        } else if (stage === 7) {
            const peer = peerState();
            if (!peer) return;
            const data = shellPeer ? peer.received : peer.received_hex;
            const fence = shellPeer ? '|' : '7c';
            if (!data.endsWith(fence) || data.split(fence).length !== index + 2) return;
            if (++index === chords.length) {
                send({kind:'scenario_complete', coverage:'key-context'});
                finished = true;
                return;
            }
            stage = 3;
        }
        ++stage;
        due = Date.now() + 400;
    } catch (error) {
        send({error:String(error), stage, index});
        finished = true;
    } finally {
        busy = false;
    }
}});
