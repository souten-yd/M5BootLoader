"""Exercise exact-wire admission against synthetic, ephemeral Ed25519 keys."""
import ctypes as c
import hashlib
import pathlib
import struct
import subprocess
import tempfile

def run(*args, **kw):
    return subprocess.run(args, check=True, capture_output=True, **kw).stdout

def main():
    with tempfile.TemporaryDirectory() as d:
        root=pathlib.Path(d)
        probe=pathlib.Path(__file__).with_name("ram_trust_envelope_probe.cpp")
        run("c++","-std=c++17","-Wall","-Wextra","-Werror","-fsanitize=undefined",
            "-fPIC","-shared",str(probe),"-o",str(root/"test.so"))
        lib=c.CDLL(str(root/"test.so"))
        lib.create_envelope.argtypes=[c.c_uint8,c.c_char_p,c.c_char_p,c.c_char_p,c.c_uint64]
        lib.create_envelope.restype=c.c_void_p
        lib.destroy_envelope.argtypes=[c.c_void_p]
        callback_type=c.CFUNCTYPE(c.c_bool,c.c_void_p,c.c_void_p,c.c_void_p)
        lib.accept_envelope.argtypes=[c.c_void_p,c.c_char_p,c.c_char_p,c.c_uint64,c.c_bool,
                                      callback_type,c.POINTER(c.c_uint64)]
        lib.accept_envelope.restype=c.c_bool
        keys=[root/"a.pem",root/"b.pem"]
        for key in keys: run("openssl","genpkey","-algorithm","ED25519","-out",str(key))
        der=run("openssl","pkey","-in",str(keys[0]),"-pubout","-outform","DER")
        assert der[:12]==bytes.fromhex("302a300506032b6570032100") and len(der)==44
        data,sig,pub=(root/name for name in ("data","sig","pub"))
        calls=[]
        @callback_type
        def check(pin,payload,signature):
            calls.append(1)
            pub.write_bytes(der[:12]+c.string_at(pin,32))
            data.write_bytes(c.string_at(payload,97))
            sig.write_bytes(c.string_at(signature,64))
            return subprocess.run(["openssl","pkeyutl","-verify","-rawin","-pubin","-keyform","DER",
                                   "-inkey",str(pub),"-sigfile",str(sig),"-in",str(data)],
                                  capture_output=True).returncode==0
        def sign(body,key=keys[0]):
            data.write_bytes(body)
            return run("openssl","pkeyutl","-sign","-rawin","-inkey",str(key),"-in",str(data))
        nonce=bytes(range(32))
        target=hashlib.sha256(b"synthetic fixture: exact endpoint plus CA").digest()
        def body(board=1,n=nonce,peer=target,earliest=1800000000,latest=1800000001,lease=22000):
            return b"M5RTC01!"+bytes([board])+n+peer+struct.pack(">QQQ",earliest,latest,lease)
        good=body()
        sig_good=sign(good)
        state=lib.create_envelope(1,der[12:],target,nonce,1000)
        out=(c.c_uint64*4)()
        def admit(wire=good,signature=sig_good,now=1015,enabled=True):
            return lib.accept_envelope(state,wire,signature,now,enabled,check,out)
        try:
            assert not admit(enabled=False) and not calls
            for bad in (body(board=2),body(n=b'x'*32),body(peer=b'y'*32),body(lease=30001),
                        body(lease=10),body(earliest=1800000002),body(latest=4102444800),
                        b"OTHER01!"+good[8:]):
                assert not admit(bad,sign(bad)) and list(out)==[0]*4
            assert not admit(now=999) and not admit(now=4001) and not calls
            assert not admit(good,sign(good,keys[1])) and len(calls)==1
            assert not admit(body(lease=21999),sig_good) and len(calls)==2
            assert admit() and list(out)==[1800000000,1800000002,1015,23000]
            assert not admit() and list(out)==[0]*4 and len(calls)==3
        finally: lib.destroy_envelope(state)
        state=lib.create_envelope(1,der[12:],target,bytes(32),1000)
        try:
            no_nonce=body(n=bytes(32))
            assert not admit(no_nonce,sign(no_nonce)) and len(calls)==3
        finally: lib.destroy_envelope(state)
        for board,key,digest,sent,received in (
            (3,der[12:],target,1000,1015),
            (1,bytes(32),target,1000,1015),
            (1,der[12:],bytes(32),1000,1015),
            (1,der[12:],target,(1<<64)-1000,(1<<64)-985),
        ):
            state=lib.create_envelope(board,key,digest,nonce,sent)
            try: assert not admit(now=received) and len(calls)==3
            finally: lib.destroy_envelope(state)
        state=lib.create_envelope(1,der[12:],target,nonce,1000)
        try:
            assert admit(now=4000) and list(out)==[1800000000,1800000004,4000,23000]
        finally: lib.destroy_envelope(state)
        print("host Ed25519 envelope: valid, max RTT and 19 negative cases; no device I/O")

if __name__ == "__main__":
    main()
