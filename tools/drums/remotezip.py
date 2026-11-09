"""Minimal seekable file over HTTP range requests so zipfile can read single members of a huge remote archive."""
import io, urllib.request


class RemoteFile(io.RawIOBase):
    def __init__(self, url, block=1 << 20):
        self.url, self.block, self.pos, self.cache = url, block, 0, {}
        req = urllib.request.Request(url, method="HEAD")
        self.size = int(urllib.request.urlopen(req, timeout=60).headers["Content-Length"])

    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos
    def seek(self, off, whence=0):
        self.pos = off if whence == 0 else self.pos + off if whence == 1 else self.size + off
        return self.pos

    def _blk(self, i):
        if i not in self.cache:
            a = i * self.block
            b = min(self.size, a + self.block) - 1
            for attempt in range(5):
                try:
                    req = urllib.request.Request(self.url, headers={"Range": "bytes=%d-%d" % (a, b)})
                    self.cache[i] = urllib.request.urlopen(req, timeout=120).read()
                    break
                except Exception:
                    if attempt == 4: raise
            if len(self.cache) > 64:
                self.cache.pop(next(iter(self.cache)))
        return self.cache[i]

    def read(self, n=-1):
        if n < 0 or self.pos + n > self.size: n = self.size - self.pos
        out, end = [], self.pos + n
        while self.pos < end:
            i, o = divmod(self.pos, self.block)
            d = self._blk(i)[o:o + (end - self.pos)]
            out.append(d); self.pos += len(d)
        return b"".join(out)

    def readinto(self, b):
        d = self.read(len(b)); b[:len(d)] = d; return len(d)
