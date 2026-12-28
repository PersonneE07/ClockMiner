"""Generates stratum test vectors with Python's hashlib, independently of the C code."""
import hashlib, json, os, random, struct, sys

def dsha(b):
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()

random.seed(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
vectors = []
for case in range(40):
    prev_internal = os.urandom(32)
    # stratum sends each 4-byte word of the header prevhash reversed
    prev_stratum = b''.join(prev_internal[i:i + 4][::-1] for i in range(0, 32, 4))
    coinb1 = os.urandom(random.randint(40, 120))
    coinb2 = os.urandom(random.randint(30, 400))
    en1 = os.urandom(random.choice([4, 8]))
    en2 = os.urandom(random.choice([2, 4, 8]))
    branches = [os.urandom(32) for _ in range(random.randint(0, 14))]
    version = random.getrandbits(32)
    nbits = 0x17000000 | random.getrandbits(23)
    ntime = random.getrandbits(32)
    root = dsha(coinb1 + en1 + en2 + coinb2)
    for b in branches:
        root = dsha(root + b)
    header = struct.pack('<I', version) + prev_internal + root + struct.pack('<III', ntime, nbits, 0)
    nonce = random.getrandbits(32)
    hdr_n = header[:76] + struct.pack('<I', nonce)
    vectors.append({
        'params': [f'job{case}', prev_stratum.hex(), coinb1.hex(), coinb2.hex(),
                   [b.hex() for b in branches], f'{version:08x}', f'{nbits:08x}', f'{ntime:08x}', case % 2 == 0],
        'en1': en1.hex(), 'en2': en2.hex(), 'header': header.hex(),
        'nonce': nonce, 'hash_with_nonce': dsha(hdr_n).hex(),
    })
with open(sys.argv[1], 'w') as f:
    json.dump(vectors, f)
print(len(vectors), 'vectors')
