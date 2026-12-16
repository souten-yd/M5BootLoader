"""Synthetic provisioning reference. No firmware, socket, credentials or persistent state."""
from dataclasses import dataclass
import hashlib
import re
import struct


@dataclass(frozen=True, slots=True)
class Target:
    board: int
    device: bytes
    sni: str
    ipv4: bytes
    port: int
    ca_der: bytes

    def digest(self) -> bytes:
        if (type(self.board) is not int or self.board not in (1, 2)
                or type(self.device) is not bytes or len(self.device) != 32 or not any(self.device)
                or type(self.ipv4) is not bytes or len(self.ipv4) != 4 or not any(self.ipv4)
                or type(self.ca_der) is not bytes or not 1 <= len(self.ca_der) <= 8192
                or type(self.port) is not int or not 1 <= self.port <= 65535):
            raise ValueError("unsupported target")
        if (type(self.sni) is not str or not 1 <= len(self.sni) <= 253
                or len(self.sni.split(".")) < 2
                or not all(re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", x)
                           for x in self.sni.split("."))):
            raise ValueError("SNI must already be canonical ASCII")
        anchor = hashlib.sha256(self.ca_der).digest()
        sni = self.sni.encode("ascii")
        return hashlib.sha256(b"M5TARGET01!" + bytes([self.board]) + self.device
                              + bytes([len(sni)]) + sni + struct.pack(">H", self.port)
                              + self.ipv4 + anchor).digest()
