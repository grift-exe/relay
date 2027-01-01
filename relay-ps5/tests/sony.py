"""Stands in for Sony's two update servers, then runs the test given on the command line against it.

python3 tests/sony.py build/host/test_updates
One port speaks plain HTTP, the others HTTPS: with the right certificate, with one for another name (localhost), and with one
signed by a stranger. Games, version pages and packages are made up."""
import hashlib, http.server, json, os, socketserver, ssl, subprocess, sys, tempfile, threading

S, G = 'https://sgst.prod.dl.playstation.net', 'http://gst.prod.dl.playstation.net'
FILES, ASKED, LOCK = {}, [], threading.Lock()


def body(seed, n):
    """Bytes that never repeat with the size of a piece, so a part in the wrong place shows."""
    one = b''.join(hashlib.sha256(b'%s %d' % (seed.encode(), i)).digest() for i in range(3331))
    return (one * (n // len(one) + 1))[:n]


def details(version, master, base):
    head = [{'contentVersion': version, 'masterVersion': master, **({'originContentVersion': base[0]} if base else {})}]
    if base:
        head += [{'contentVersion': base[0], 'masterVersion': base[1]}, {'contentVersion': '01.000.000', 'masterVersion': '09.99', 'originContentVersion': base[0]}]
    return b'\x7fCNT' + b'\0{\0' * 1500 + b'\0'.join(json.dumps(d, indent=2).replace('\n', '\r\n').encode() for d in head) + b'\0\xff'


def package(name, version, sizes, base):
    parts, at, whole = [], 0, b''
    for i, n in enumerate(sizes):
        last = i == len(sizes) - 1
        data = body(name + str(i), n)
        if last and base is not False:
            d = details(version, '02.00', base)
            data = d + data[len(d):]
        url = (S if last else G) + f'/{name}/part{i}.pkg'
        FILES[url.split('/', 3)[3]] = data
        parts.append({'url': url, 'fileOffset': at, 'fileSize': n, 'hashValue': hashlib.sha256(data).hexdigest()})
        at += n
        whole += data
    FILES[f'{name}/chunk.crc'] = body(name + 'crc', 6168)
    FILES[f'{name}/list.json'] = json.dumps({
        'originalFileSize': at, 'packageDigest': hashlib.sha256(whole).hexdigest(), 'numberOfSplitFiles': len(parts), 'pieces': parts,
        'playgoChunkCrcUrl': f'{S}/{name}/chunk.crc', 'playgoChunkCrcHashValue': hashlib.sha256(FILES[f'{name}/chunk.crc']).hexdigest()}).encode()
    return whole


def page(tid, content, packages, extra=''):
    rows = ''.join(f'<package content_ver="{v}" delta_url="{G}/{n}/delta.pkg" manifest_url="{S}/{n}/list.json" system_ver="{int(fw, 16)}"/>' for v, n, fw in packages)
    FILES[f'np/{tid}.xml'] = f'<?xml version="1.0"?><title_patch>{extra}<app_tag content_id="{content}" name="x">{rows}</app_tag></title_patch>'.encode()


def game(root, tid, version, kind='store', name='', base=('01.000.000', '01.02'), url=None):
    content = f'UP0000-{tid}_00-TESTGAME00000000'
    os.makedirs(f'{root}/appmeta/{tid}')
    os.makedirs(f'{root}/app/{tid}')
    uri = (f'{S}/np/{tid}.xml' if url is None else url).ljust(300)
    json.dump({'contentId': content, 'contentVersion': version, 'versionFileUri': uri, 'localizedParameters': {
        'defaultLanguage': 'de-DE', 'de-DE': {'titleName': name or tid}}}, open(f'{root}/appmeta/{tid}/param.json', 'w'))
    if kind == 'folder':
        open(f'{root}/app/{tid}/mount.lnk', 'w').write(root)
        return content
    first = body(tid, 70001)
    open(f'{root}/app/{tid}/app.pkg', 'wb').write(first + details(version, '01.12', base))
    rec = {'fake': True} if kind == 'package' else {'pieces': [{'url': 'x', 'fileOffset': 0, 'fileSize': 70001}, {'url': 'y', 'fileOffset': 70001, 'fileSize': 5}]}
    json.dump(rec, open(f'{root}/app/{tid}/app.json', 'w'))
    return content


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    log_message = lambda *a: None

    def do_GET(self):
        path = self.path[1:]
        with LOCK:
            ASKED.append(('https' if isinstance(self.connection, ssl.SSLSocket) else 'http', self.headers['Host'], path, self.headers.get('Range', '')))
        if path == 'asked':
            data = json.dumps(ASKED).encode()
        elif path.startswith('pieces/'):
            how, data = path.split('/')[1], FILES['a11/chunk.crc']
            self.send_response(200); self.send_header('Transfer-Encoding', 'chunked'); self.end_headers()
            for at, n in (0, 1), (1, 4000), (4001, 9999):
                one = data[at:at + n]
                self.wfile.write(b'%X%s\r\n%s\r\n' % (len(one), b';x=y' if at else b'', one))
            self.wfile.write(b'0\r\n\r\n' if how == 'whole' else b'what\r\n' if how == 'odd' else b'')
            self.close_connection = True
            return
        elif path in FILES:
            data = FILES[path]
        else:
            self.send_response(404); self.send_header('Content-Length', '0'); self.end_headers()
            return
        r = self.headers.get('Range')
        if r:
            a, b = r.split('=')[1].split('-')
            a, b = int(a), min(int(b or len(data)), len(data) - 1)
            self.send_response(206); self.send_header('Content-Range', f'bytes {a}-{b}/{len(data)}')
            data = data[a:b + 1]
        else:
            self.send_response(200)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except OSError:
            pass


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    request_queue_size = 64

    def handle_error(self, *a):
        pass


def serve(cert=None):
    s = Server(('127.0.0.1', 0), Handler)
    if cert:
        c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        c.load_cert_chain(cert + '.pem', cert + '.key')
        s.socket = c.wrap_socket(s.socket, server_side=True, do_handshake_on_connect=False)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s.server_port


def certificates(d):
    run = lambda *a: subprocess.run(['openssl', *a], check=True, capture_output=True)
    for ca in 'root', 'stranger':
        run('req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', f'{d}/{ca}.key', '-out', f'{d}/{ca}.pem', '-days', '2', '-subj', f'/CN=Test {ca}')
    for name, ca, host in ('good', 'root', '*.prod.dl.playstation.net'), ('other', 'root', 'localhost'), ('fake', 'stranger', '*.prod.dl.playstation.net'):
        run('req', '-newkey', 'rsa:2048', '-nodes', '-keyout', f'{d}/{name}.key', '-out', f'{d}/{name}.csr', '-subj', f'/CN={host}')
        open(f'{d}/ext', 'w').write(f'subjectAltName=DNS:{host}\n')
        run('x509', '-req', '-in', f'{d}/{name}.csr', '-CA', f'{d}/{ca}.pem', '-CAkey', f'{d}/{ca}.key', '-CAcreateserial', '-days', '2', '-extfile', f'{d}/ext', '-out', f'{d}/{name}.pem')


def main():
    with tempfile.TemporaryDirectory() as d:
        root = f'{d}/user'
        certificates(d)
        base = ('01.000.000', '01.02')
        # An update that fits, in three parts that end in the middle of a piece; the page has an add-on and another edition too
        c = game(root, 'PPSA00001', '01.000.010', name='Alpha: Test/Game')
        whole = package('a11', '01.000.011', [9000001, 20000003, 5000007], base)
        package('odd', '09.000.000', [100, 100], base)
        page('PPSA00001', c, [('01.000.009', 'odd', '09000000'), ('01.000.011', 'a11', '12200005')],
             f'<ac_tag content_id="{c}"><package content_ver="09.000.000" manifest_url="{S}/odd/list.json" system_ver="1"/></ac_tag>'
             f'<app_tag content_id="JP0000-PPSA00001_00-TESTGAME00000000"><package content_ver="09.000.000" manifest_url="{S}/odd/list.json" system_ver="1"/></app_tag>')
        # Needs a newer system, but an older one that is still newer than the installed fits
        page('PPSA00002', game(root, 'PPSA00002', '01.000.000'), [('01.000.003', 'a11', '14600000'), ('01.000.002', 'a11', '14420000')])
        page('PPSA00003', game(root, 'PPSA00003', '01.000.000'), [('01.000.003', 'a11', '14600000')])
        page('PPSA00004', game(root, 'PPSA00004', '01.000.000', base=('01.001.000', '01.03')), [('01.000.003', 'a11', '10000000')])    # another base
        page('PPSA00005', game(root, 'PPSA00005', '01.000.000', kind='package'), [('01.000.003', 'a11', '99000000')])
        page('PPSA00006', game(root, 'PPSA00006', '01.000.000', kind='folder'), [('01.000.003', 'a11', '10000000')])
        page('PPSA00007', game(root, 'PPSA00007', '01.000.003'), [('01.000.003', 'a11', '10000000')])     # up to date
        game(root, 'PPSA00008', '01.000.003')                                                             # Sony has no page
        game(root, 'PPSA00009', '01.000.003', url='https://example.org/version.xml')                      # never asked
        page('PPSA98135', game(root, 'PPSA98135', '01.000.003', kind='folder'), [('09.000.003', 'a11', '10000000')])   # Relay itself
        page('CUSA00001', game(root, 'CUSA00001', '01.00'), [('09.00', 'a11', '10000000')])
        # Its list leads somewhere else
        page('PPSA00010', game(root, 'PPSA00010', '01.000.000'), [('01.000.002', 'evil', '10000000')])
        FILES['evil/list.json'] = json.dumps({'originalFileSize': 9, 'pieces': [{'url': 'http://example.org/x.pkg', 'fileOffset': 0, 'fileSize': 9}]}).encode()
        open(f'{d}/whole', 'wb').write(whole)
        ports = [serve(), serve(f'{d}/good'), serve(f'{d}/other'), serve(f'{d}/fake')]
        sys.stdout.flush()
        sys.exit(subprocess.run([sys.argv[1], d, *map(str, ports)]).returncode)


main()
