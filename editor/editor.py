#!/usr/bin/env python3
"""OpenD74 codeplug editor: a local web page for the TH-D74's memory channels.

  .venv/bin/python editor/editor.py [--port 7474] [--file codeplug.od74] [--no-browser]

Serves http://127.0.0.1:7474 on this computer only. Reading uses ID and ZR (OpenD74's memory read). Writing uses the
radio's own PC programming mode (class Programming), only for memory channels, and only after a backup.
"""
import argparse
import csv
import glob
import http.server
import io
import json
import os
import re
import sys
import threading
import time
import webbrowser

import codeplug

HERE = os.path.dirname(os.path.abspath(__file__))
MIRROR = 0xC0C00000
BLOCK = 100
BACKUPS = os.path.join(HERE, '..', 'backups', 'editor')     # not in git: codeplugs hold callsign and IDs


class Radio:
    def __init__(self, port):
        import serial
        try:
            self.s = serial.Serial(port, 115200, timeout=1, write_timeout=3, exclusive=True)
        except serial.SerialException as e:
            if any(w in str(e).lower() for w in ('lock', 'busy', 'denied')):     # Windows: 'Access is denied'
                raise OSError('Another program is using the radio. Close it and try again.') from e
            raise OSError("Can't open the radio's USB port. Check the cable and that the radio is on.") from e
        self.s.reset_input_buffer()

    def close(self):
        self.s.close()

    def cmd(self, c):
        self.s.write(c.encode() + b'\r')
        return self.s.read_until(b'\r').decode('latin1').strip()

    def block(self, addr, n):
        """read twice: a link error must not end up in a codeplug"""
        for _ in range(5):
            r = [self.cmd(f'ZR {addr:08X},{n:X}') for _ in range(2)]
            if r[0] == r[1] and re.fullmatch(r'ZR [0-9A-Fa-f]{%d}' % (2 * n), r[0]):
                return bytes.fromhex(r[0][3:])
            time.sleep(.1)
            self.s.reset_input_buffer()
        raise OSError('The radio stopped answering. Check the cable and read again.')


class Programming:
    """the radio's PC programming mode (firmware 0xC00646E4..0xC0064A3C): after '0M PROGRAM', binary commands
         R a2 a1 a0 n          -> W a2 a1 a0 n + data; then ACK both ways
         W a2 a1 a0 n + data   -> ACK once it is stored           (n = 0: 256 bytes)
         E                     -> ACK, and the radio restarts
    Nothing else is ever sent: that mode has other commands."""
    ACK, NAK = b'\x06', b'\x15'

    def __init__(self, radio):
        self.s = radio.s
        a = radio.cmd('0M PROGRAM')
        if a != '0M':
            raise OSError('The radio did not enter programming mode. Nothing was written.')
        time.sleep(.3)
        self.s.reset_input_buffer()
        self.s.timeout = 5

    def read(self, addr):
        h = addr.to_bytes(3, 'big') + b'\0'
        self.s.write(b'R' + h)
        d = self.s.read(5 + 256)
        if len(d) != 261 or d[:5] != b'W' + h:
            raise OSError('The radio gave an unexpected answer in programming mode.')
        self.s.write(self.ACK)
        if self.s.read(1) != self.ACK:
            raise OSError('The radio stopped answering in programming mode.')
        return d[5:]

    def write(self, addr, data):
        if len(data) != 256 or addr % 256 or not any(codeplug.area(addr + j) for j in range(256)):
            raise ValueError('Refused to write outside the parts of the codeplug the editor knows.')
        self.s.write(b'W' + addr.to_bytes(3, 'big') + b'\0' + data)
        if self.s.read(1) != self.ACK:
            raise OSError('The radio did not confirm a write.')

    def leave(self):
        self.s.write(b'E')
        return self.s.read(1) == self.ACK


class Stale(OSError):
    """the radio no longer holds what was read"""


def write_channels(radio, base, img, progress=lambda f: None):
    """writes the blocks that differ. base: what the radio must still hold where it was edited; raises before writing
    anything if it does not. Returns what the radio holds afterwards in those blocks, as {address: bytes}."""
    todo = codeplug.blocks(base, img)
    if not todo:
        raise ValueError('There are no changes to write.')
    p = Programming(radio)
    wrote, plan = False, {}
    try:
        for a in todo:
            plan[a] = codeplug.merge(a, base[a:a + 256], img[a:a + 256], p.read(a))
            if plan[a] is None:
                raise Stale('The radio\'s data has changed since you read it. Nothing was written.')
        for i, a in enumerate(todo):
            wrote = True
            p.write(a, plan[a])
            progress((i + 1) / len(todo))
        for a in todo:
            if p.read(a) != plan[a]:
                raise OSError('A block read back differently from what was written.')
        return plan
    except Exception as e:
        if wrote:
            raise OSError(f'{e} Some changes may be on the radio. Read the radio again to see what it holds; '
                          'the backup made before writing has the old data.') from e
        raise
    finally:
        try:
            p.leave()
        except Exception:
            pass                                  # the radio leaves programming mode by itself after a while


USB_ID = (0x2166, 0x600B)                   # the TH-D74 (as in install.py)


def ports():
    """the radio's serial port on any system: COM3 on Windows, /dev/cu.usbmodem… on macOS, /dev/ttyACM… on Linux"""
    try:
        from serial.tools import list_ports
        found = [p.device for p in list_ports.comports() if (p.vid, p.pid) == USB_ID]
    except Exception:
        found = []
    return sorted(set(found)) or sorted(glob.glob('/dev/cu.usbmodem*') + glob.glob('/dev/ttyACM*'))


class State:
    def __init__(self):
        self.lock = threading.Lock()
        self.img = None                           # the codeplug being edited
        self.base = None                          # as read from the radio or the file
        self.from_radio = False
        self.source = ''
        self.job = {'state': 'idle', 'done': 0, 'error': ''}

    def load(self, img, source, from_radio=False):
        codeplug.decode(img)                      # raises ValueError for anything else
        self.img, self.base, self.source, self.from_radio = img, img, source, from_radio

    def edit(self, n, form):
        with self.lock:
            if self.job['state'] != 'idle':
                raise OSError('Wait until the radio is finished.')
            if self.img is None:
                raise ValueError('No codeplug is open.')
            self.img = codeplug.edit(self.img, n, form)

    def edit_group(self, g, name):
        with self.lock:
            if self.job['state'] != 'idle' or self.img is None:
                raise OSError('Wait until the radio is finished.')
            self.img = codeplug.set_group(self.img, g, name)

    def edit_list(self, sec, i, key, value):
        with self.lock:
            if self.job['state'] != 'idle' or self.img is None:
                raise OSError('Wait until the radio is finished.')
            self.img = codeplug.set_list(self.img, sec, i, key, value)

    def apply(self, f, *a):
        """run an editing function codeplug.f(img, *a) on the codeplug being edited"""
        with self.lock:
            if self.job['state'] != 'idle' or self.img is None:
                raise OSError('Wait until the radio is finished.')
            self.img = f(self.img, *a)

    def edit_setting(self, sid, value):
        with self.lock:
            if self.job['state'] != 'idle' or self.img is None:
                raise OSError('Wait until the radio is finished.')
            self.img = codeplug.set_menu(self.img, sid, value)

    def revert(self, n=None, group=None, lst=None, i=None, setting=None):
        """undo channel n, group name g, list entry (lst, i), menu setting, or everything"""
        with self.lock:
            if self.job['state'] != 'idle' or self.img is None:
                raise OSError('Wait until the radio is finished.')
            if lst in ('rpt', 'csl', 'rptnames'):        # a whole D-STAR list: its links tie the entries together
                ranges = {'rpt': [(codeplug.RPT, codeplug.RPT_HT), (codeplug.RPT_HT, codeplug.RPT_HT + 4)],
                          'csl': [(codeplug.CSL, codeplug.CSL + 0x40 * codeplug.CSL_N), (codeplug.CSL_HT, codeplug.CSL_HT + 4)],
                          'rptnames': [(a, a + 16 * n) for a, n in codeplug.RPT_NAMES.values()]}[lst]
                img = bytearray(self.img)
                for a, b in ranges:
                    img[a:b] = self.base[a:b]
                self.img = bytes(img)
            elif setting is not None:
                img = bytearray(self.img)
                for a, b in codeplug.menu_ranges(codeplug.MENU_BY_ID[str(setting)]):
                    img[a:b] = self.base[a:b]
                self.img = bytes(img)
            elif lst is not None:
                d = codeplug.LISTS[lst]
                img = bytearray(self.img)
                ranges = [(f['addr'](i), f['size'] + (1 if f['kind'] == 'fm' else 0)) for f in d['fields']] if i is not None \
                    else [(d['pick'][0], 1)]
                for a, k in ranges:
                    img[a:a + k] = self.base[a:a + k]
                self.img = bytes(img)
            elif group is not None:
                g = codeplug.number(group, 'Group', 0, codeplug.GROUPS - 1)
                a = codeplug.GROUP_NAMES + 16 * g
                self.img = self.img[:a] + self.base[a:a + 16] + self.img[a + 16:]
            elif n is None:
                self.img = self.base
            else:
                n = codeplug.number(n, 'Channel', 0, codeplug.ALL - 1)
                self.img = codeplug.copy_channels(self.base, self.img, [n])

    def start_write(self, port):
        with self.lock:
            if self.job['state'] != 'idle':
                raise OSError('The radio is busy.')
            if self.img is None or not self.from_radio:
                raise ValueError('Read the radio first. Only changes to what was read can be written.')
            if self.img == self.base:
                raise ValueError('There are no changes to write.')
            self.job = {'state': 'writing', 'done': 0, 'error': ''}
        threading.Thread(target=self.write, args=(port,), daemon=True).start()

    def backup(self):
        os.makedirs(BACKUPS, mode=0o700, exist_ok=True)
        path = os.path.join(BACKUPS, time.strftime('before-write-%Y-%m-%d-%H%M%S.od74'))
        with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
            f.write(self.base)

    def write(self, port):
        r = None
        try:
            found = ports()
            port = port or (found[0] if found else None)
            if port not in found:
                raise OSError('No radio found. Nothing was written. Connect it with USB, turn it on, and try again.')
            r = Radio(port)
            if r.cmd('ID') != 'ID TH-D74':
                raise OSError('The device on USB did not answer as a TH-D74. Nothing was written.')
            self.backup()
            held = write_channels(r, self.base, self.img, lambda f: self.job.update(done=f))
            img = bytearray(self.img)
            for a, d in held.items():
                img[a:a + 256] = d
            self.img = self.base = bytes(img)
            self.source = 'Radio, written ' + time.strftime('%H:%M')
            self.job = {'state': 'idle', 'done': 1, 'error': '', 'note': 'Written and checked. The radio is restarting.'}
        except (OSError, ValueError) as e:
            self.job = {'state': 'idle', 'done': 0, 'error': str(e), 'stale': isinstance(e, Stale)}
        except Exception as e:
            self.job = {'state': 'idle', 'done': 0, 'error': f'The connection to the radio was lost ({type(e).__name__}). '
                        'Turn the radio off and on, then read it again to see what it holds.'}
        finally:
            if r:
                r.close()

    def start_read(self, port, keep=False):
        with self.lock:
            if self.job['state'] != 'idle':
                raise OSError('The radio is busy.')
            self.job = {'state': 'reading', 'done': 0, 'error': ''}
        threading.Thread(target=self.read, args=(port, keep), daemon=True).start()

    def read(self, port, keep=False):
        """keep: put the unsaved edits on top of what the radio holds now"""
        r = None
        try:
            found = ports()
            port = port or (found[0] if found else None)
            if port not in found:
                raise OSError('No radio found. Connect it with USB, turn it on, and try again.')
            r = Radio(port)
            if r.cmd('ID') != 'ID TH-D74':
                raise OSError('The device on USB did not answer as a TH-D74. If the radio is in programming mode, '
                              'turn it off and on again.')
            if not r.cmd(f'ZR {MIRROR:08X},4').startswith('ZR '):
                raise OSError('This radio does not run the OpenD74 firmware, which the editor needs to read it.')
            img = bytearray()
            while len(img) < codeplug.IMAGE_SIZE:
                img += r.block(MIRROR + len(img), min(BLOCK, codeplug.IMAGE_SIZE - len(img)))
                self.job['done'] = len(img) / codeplug.IMAGE_SIZE
            edits = codeplug.changed(self.base, self.img) if keep and self.img is not None else []
            mine = self.img
            self.load(bytes(img), 'Radio, read ' + time.strftime('%H:%M'), from_radio=True)
            if edits:
                self.img = codeplug.copy_channels(mine, self.base, edits)
            self.job = {'state': 'idle', 'done': 1, 'error': '',
                        'note': 'Radio read again. Your changes are kept: check them, then write.' if edits else ''}
        except (OSError, ValueError) as e:
            self.job = {'state': 'idle', 'done': 0, 'error': str(e)}
        except Exception as e:                    # pyserial raises its own types when the cable is pulled
            self.job = {'state': 'idle', 'done': 0, 'error': f'The connection to the radio was lost ({type(e).__name__}).'}
        finally:
            if r:
                r.close()

    def view(self):
        d = {'loaded': self.img is not None, 'source': self.source, 'job': self.job, 'ports': ports()}
        if self.img is not None:
            d.update(codeplug.decode(self.img), changes=self.changes(), from_radio=self.from_radio, menu_defs=codeplug.MENU,
                     tones=codeplug.TONES, dcs=codeplug.DCS)
        return d

    def changes(self):
        out = []
        for n in codeplug.changed(self.base, self.img):
            old, new = codeplug.channel(self.base, n), codeplug.channel(self.img, n)
            out.append({'section': 'channel', 'n': n, 'kind': 'Add' if not old else 'Delete' if not new else 'Change',
                        'label': f'channel {codeplug.label(n)} {(new or old)["name"]}',
                        'was': old['name'] if old and new and old['name'] != new['name'] else ''})
        lb, li = codeplug.lists(self.base), codeplug.lists(self.img)
        for sec, d in li.items():
            if d.get('pick') != lb[sec].get('pick'):
                out.append({'section': 'list', 'list': sec, 'n': None, 'kind': 'Change', 'was': '',
                            'label': f'{d["title"]}: in use ' + ('none' if d['pick'] is None else d['rows'][d['pick']]['row'])})
            for r, o in zip(d['rows'], lb[sec]['rows']):
                if any(r[f['key']] != o[f['key']] for f in d['fields']):
                    show = ' '.join(r[f['key']] for f in d['fields'] if r[f['key']]) or '(empty)'
                    was = ' '.join(o[f['key']] for f in d['fields'] if o[f['key']])
                    out.append({'section': 'list', 'list': sec, 'n': r['i'], 'kind': 'Change', 'label': f'{d["title"]} {r["row"]}: {show}',
                                'was': was})
        for m, o, x in zip(codeplug.MENU, codeplug.menu(self.base), codeplug.menu(self.img)):
            if o['value'] != x['value']:
                out.append({'section': 'setting', 'n': m['id'], 'kind': 'Set', 'was': o['text'],
                            'label': f'{m["menu"]} {m["label"]} to {x["text"]}'})
        ob, oi = codeplug.dstar_lists(self.base), codeplug.dstar_lists(self.img)
        for key, kind, title, show in (('repeaters', 'rpt', 'repeater', lambda r: f'{r["call"].strip()} {r["name"]}'),
                                       ('callsigns', 'csl', 'callsign list entry', lambda r: f'{r["call"].strip()} {r["name"]}')):
            old, new = {r['i']: r for r in ob[key]}, {r['i']: r for r in oi[key]}
            for i in sorted(set(old) | set(new)):
                if i not in old or i not in new or old[i] != new[i]:
                    k = 'Add' if i not in old else 'Delete' if i not in new else 'Change'
                    out.append({'section': kind, 'n': i, 'kind': k, 'label': f'{title} {show(new.get(i) or old[i])}', 'was': ''})
            if [r['i'] for r in ob[key] if r['i'] in new] != [r['i'] for r in oi[key] if r['i'] in old]:
                out.append({'section': kind, 'n': None, 'kind': 'Reorder', 'label': f'{title}s', 'was': ''})
        for kind, names in oi['rpt_names'].items():
            for j, (a, b) in enumerate(zip(ob['rpt_names'][kind], names)):
                if a != b:
                    out.append({'section': 'rptnames', 'n': j, 'kind': 'Rename', 'label': f'repeater {kind} {j} to {b}', 'was': a})
        for g in range(codeplug.GROUPS):
            old, new = codeplug.group_name(self.base, g), codeplug.group_name(self.img, g)
            if old != new:
                out.append({'section': 'group', 'n': g, 'kind': 'Rename', 'label': f'group {g} to {new}', 'was': old})
        return out

    def csv(self):
        d = codeplug.decode(self.img)
        out = io.StringIO()
        w = csv.writer(out)
        w.writerow(['Channel', 'Name', 'RX MHz', 'TX MHz', 'Radio mode', 'Mode', 'Call type', 'Target', 'Timeslot',
                    'Color code', 'RAN', 'DG-ID', 'UR call', 'RPT1', 'RPT2', 'Tone', 'Group', 'Scan skip'])
        for c in d['channels']:
            kind = '' if 'private' not in c else 'private' if c['private'] else 'group'
            w.writerow([c['n'], c['name'], f"{c['freq'] / 1e6:.6f}", f"{c['tx'] / 1e6:.6f}", c['stock'],
                        c['mode'] + (' (receive only)' if c['rxonly'] else ''), kind, c.get('target', ''), c.get('slot', ''),
                        c.get('cc', ''), c.get('ran', ''), c.get('dgid', ''), c['ur'], c.get('rpt1', ''), c.get('rpt2', ''),
                        c['tone'], '' if c['group'] is None else d['groups'][c['group']], 'yes' if c['skip'] else ''])
        return out.getvalue().encode()


class Handler(http.server.BaseHTTPRequestHandler):
    state = None

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype='application/json', name=None):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.send_header('X-Content-Type-Options', 'nosniff')
        self.send_header('Content-Security-Policy', "default-src 'none'; style-src 'unsafe-inline'; "
                         "script-src 'unsafe-inline'; connect-src 'self'; img-src data:; frame-ancestors 'none'")
        if name:
            self.send_header('Content-Disposition', f'attachment; filename="{name}"')
        self.end_headers()
        self.wfile.write(body)

    def allowed(self):
        """only pages from this server: a codeplug holds the owner's callsign and IDs"""
        host = self.headers.get('Host', '')
        ok = host in (f'127.0.0.1:{self.server.server_port}', f'localhost:{self.server.server_port}')
        if self.command == 'POST':
            ok = ok and self.headers.get('X-OpenD74') == '1' and self.headers.get('Origin') in (None, f'http://{host}')
        if not ok:
            self.send(403, {'error': 'Not allowed.'})
        return ok

    def do_GET(self):
        if not self.allowed():
            return
        st, stamp = self.state, time.strftime('%Y-%m-%d-%H%M')
        if self.path == '/':
            with open(os.path.join(HERE, 'index.html'), 'rb') as f:
                return self.send(200, f.read(), 'text/html; charset=utf-8')
        if self.path == '/api/state':
            return self.send(200, st.view())
        if self.path == '/api/job':
            return self.send(200, st.job)
        if self.path in ('/api/file', '/api/csv') and st.img is None:
            return self.send(409, {'error': 'No codeplug is open.'})
        if self.path == '/api/file':
            return self.send(200, st.img, 'application/octet-stream', f'codeplug-{stamp}.od74')
        if self.path == '/api/csv':
            return self.send(200, st.csv(), 'text/csv; charset=utf-8', f'channels-{stamp}.csv')
        self.send(404, {'error': 'Not found.'})

    def do_POST(self):
        if not self.allowed():
            return
        try:
            n = int(self.headers.get('Content-Length') or 0)
            if not 0 <= n <= 4 * codeplug.IMAGE_SIZE:
                raise ValueError('That file is too large to be a codeplug.')
            body = self.rfile.read(n)
            if self.path == '/api/read':
                q = json.loads(body or b'{}')
                self.state.start_read(q.get('port'), bool(q.get('keep')))
            elif self.path == '/api/write':
                self.state.start_write(json.loads(body or b'{}').get('port'))
            elif self.path == '/api/channel':
                q = json.loads(body)
                self.state.edit(q['n'], q['form'])
            elif self.path == '/api/group':
                q = json.loads(body)
                self.state.edit_group(q['g'], q['name'])
            elif self.path == '/api/repeater':
                q = json.loads(body)
                self.state.apply(codeplug.set_repeater, q.get('i'), q['form'])
            elif self.path == '/api/callsign':
                q = json.loads(body)
                self.state.apply(codeplug.set_callsign, q.get('i'), q['form'])
            elif self.path == '/api/dlist':
                q = json.loads(body)
                if q['op'] == 'delete':
                    self.state.apply(codeplug.list_delete, q['kind'], q['i'])
                else:
                    self.state.apply(codeplug.list_move, q['kind'], q['i'], -1 if q['op'] == 'up' else 1)
            elif self.path == '/api/rptname':
                q = json.loads(body)
                self.state.apply(codeplug.set_rpt_name, q['kind'], q['j'], q['name'])
            elif self.path == '/api/setting':
                q = json.loads(body)
                self.state.edit_setting(q['id'], q.get('value'))
            elif self.path == '/api/list':
                q = json.loads(body)
                self.state.edit_list(q['list'], q.get('i'), q['key'], q.get('value'))
            elif self.path == '/api/revert':
                q = json.loads(body or b'{}')
                self.state.revert(q.get('n'), q.get('group'), q.get('list'), q.get('i'), q.get('setting'))
            elif self.path == '/api/open':
                self.state.load(body, 'File')
            else:
                return self.send(404, {'error': 'Not found.'})
            self.send(200, {'ok': True})
        except (ValueError, OSError, KeyError, TypeError, AttributeError) as e:
            self.close_connection = True
            self.send(400, {'error': str(e) if isinstance(e, (ValueError, OSError)) else 'The request was not understood.'})


def make_server(port, state):
    h = type('H', (Handler,), {'state': state})
    return http.server.ThreadingHTTPServer(('127.0.0.1', port), h)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, default=7474)
    ap.add_argument('--file')
    ap.add_argument('--no-browser', action='store_true')
    a = ap.parse_args()
    st = State()
    if a.file:
        with open(a.file, 'rb') as f:
            st.load(f.read(), os.path.basename(a.file))
    try:
        srv = make_server(a.port, st)
    except OSError:
        sys.exit(f'Port {a.port} is in use. The editor may already be running; otherwise choose another with --port.')
    url = f'http://127.0.0.1:{srv.server_port}'
    print(f'OpenD74 codeplug editor: {url}  (Ctrl-C to stop)', flush=True)
    if not a.no_browser:
        webbrowser.open(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
