"""Minimal Stratum v1 pool for testing. Checks every submitted share with hashlib."""
import asyncio, hashlib, json, os, struct, sys, time

DIFF = float(sys.argv[2]) if len(sys.argv) > 2 else 0.00002
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 3333
LOG = sys.argv[3] if len(sys.argv) > 3 else 'pool_log.json'
DIFF1 = 0xffff * 2 ** 208
BLOCK_S = float(os.environ.get('BLOCK_S', 45))       # a new network block every BLOCK_S seconds
DROP_EVERY = int(os.environ.get('DROP_EVERY', 0))    # every Nth block arrives while the client is cut off
chain = {'height': 981838, 'prev': os.urandom(32), 'blocks': 0}
clients = set()

stats = {'subscribed': 0, 'authorized': [], 'submits': 0, 'valid': 0, 'invalid': 0, 'stale': 0,
         'duplicates': 0, 'jobs_sent': 0, 'best': 0.0, 'errors': [], 'en2_seen': []}


def dsha(b):
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()


def save():
    with open(LOG, 'w') as f:
        json.dump(stats, f)


class Job:
    def __init__(self, n, prev, height):
        self.id = f'{n:x}'
        self.prev = prev
        # real coinbase start: version, one input, null outpoint, script with the BIP34 height
        self.coinb1 = (b'\x01\x00\x00\x00\x01' + b'\x00' * 32 + b'\xff' * 4 + b'\x30\x03'
                       + (height + 1).to_bytes(3, 'little') + os.urandom(16))
        self.coinb2 = os.urandom(90)
        self.branch = [os.urandom(32) for _ in range(n % 5 + 2)]
        self.version = 0x20000000
        self.nbits = 0x17034219
        self.ntime = int(time.time())

    def notify(self, clean):
        prev_stratum = b''.join(self.prev[i:i + 4][::-1] for i in range(0, 32, 4))
        return {'id': None, 'method': 'mining.notify', 'params': [
            self.id, prev_stratum.hex(), self.coinb1.hex(), self.coinb2.hex(), [b.hex() for b in self.branch],
            f'{self.version:08x}', f'{self.nbits:08x}', f'{self.ntime:08x}', clean]}

    def header(self, en1, en2, ntime, nonce):
        root = dsha(self.coinb1 + en1 + en2 + self.coinb2)
        for b in self.branch:
            root = dsha(root + b)
        return struct.pack('<I', self.version) + self.prev + root + struct.pack('<III', ntime, self.nbits, nonce)


async def client(reader, writer):
    en1 = os.urandom(4)
    jobs = {}
    seen = set()
    n = 0

    async def send(obj):
        writer.write((json.dumps(obj) + '\n').encode())
        await writer.drain()

    async def new_job(clean):
        nonlocal n
        n += 1
        j = Job(n, chain['prev'], chain['height'])
        if clean:
            jobs.clear()
        jobs[j.id] = j
        stats['jobs_sent'] += 1
        await send(j.notify(clean))

    async def ticker():
        k = 0
        while True:
            await asyncio.sleep(15)
            k += 1
            await new_job(False)

    tick = None
    try:
        while True:
            line = await reader.readline()
            if not line:
                break
            msg = json.loads(line)
            m, mid, p = msg.get('method'), msg.get('id'), msg.get('params', [])
            if m == 'mining.subscribe':
                stats['subscribed'] += 1
                await send({'id': mid, 'result': [[['mining.notify', 'x']], en1.hex(), 4], 'error': None})
            elif m == 'mining.authorize':
                stats['authorized'].append(p[0])
                await send({'id': mid, 'result': True, 'error': None})
                await send({'id': None, 'method': 'mining.set_difficulty', 'params': [DIFF]})
                await new_job(True)
                tick = asyncio.ensure_future(ticker())
                clients.add((new_job, writer))
            elif m == 'mining.suggest_difficulty':
                await send({'id': mid, 'result': True, 'error': None})
            elif m == 'mining.submit':
                stats['submits'] += 1
                user, jid, en2h, ntimeh, nonceh = p
                j = jobs.get(jid)
                ok = False
                if not j:
                    stats['stale'] += 1
                else:
                    en2 = bytes.fromhex(en2h)
                    if en2h not in stats['en2_seen']:
                        stats['en2_seen'].append(en2h)
                    key = (jid, en2h, ntimeh, nonceh)
                    if key in seen:
                        stats['duplicates'] += 1
                    seen.add(key)
                    h = dsha(j.header(en1, en2, int(ntimeh, 16), int(nonceh, 16)))
                    d = DIFF1 / int.from_bytes(h, 'little')
                    stats['best'] = max(stats['best'], d)
                    if d >= DIFF and len(nonceh) == 8 and len(en2) == 4:
                        ok = True
                        stats['valid'] += 1
                    else:
                        stats['invalid'] += 1
                        stats['errors'].append({'diff': d, 'params': p})
                await send({'id': mid, 'result': ok, 'error': None if ok else [23, 'low difficulty', None]})
            save()
    except (ConnectionError, ValueError):
        pass
    finally:
        if tick:
            tick.cancel()
        clients.discard((new_job, writer))
        writer.close()


async def chain_ticker():
    while True:
        await asyncio.sleep(BLOCK_S)
        chain['height'] += 1
        chain['prev'] = os.urandom(32)
        chain['blocks'] += 1
        stats['blocks'] = chain['blocks']
        stats['height'] = chain['height']
        stats.setdefault('block_times', []).append(time.time())
        cut = DROP_EVERY and chain['blocks'] % DROP_EVERY == 0
        for nj, w in list(clients):
            if cut:
                stats['drops'] = stats.get('drops', 0) + 1
                w.close()           # the client reconnects and finds the new block on its first job
            else:
                try:
                    await nj(True)
                except ConnectionError:
                    pass
        save()


async def main():
    save()
    server = await asyncio.start_server(client, '0.0.0.0', PORT)
    asyncio.ensure_future(chain_ticker())
    async with server:
        await server.serve_forever()

asyncio.run(main())
