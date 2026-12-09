"""Pins where the arm64 image of the binary loads: 480 GiB up, clear of the macOS allocator.

At the toolchain's own address, 32 GiB, macOS 26 puts its allocator over a large image on
about one start in 500, and every fork from such a process then spins forever. The address
is read from the file, as the loader reads it: the launcher carries each architecture's
executable header in a printf, and the program headers sit where that header says."""

import re
import struct

import pytest

ARM64 = 183
LOAD = 1
IMAGE_BASE = 0x7800000000
MAGIC = b"\x7fELF"
HEADER_PRINTF = re.compile(rb"printf '(\\177ELF[^']*)'")
OCTAL = re.compile(rb"\\([0-7]{1,3})")


def _headers(data):
  """Every executable header the file offers a loader: its own first bytes, and each one its launcher prints."""
  headers = [data[:64]] if data.startswith(MAGIC) else []
  for m in HEADER_PRINTF.finditer(data[:65536]):
    headers.append(OCTAL.sub(lambda o: bytes([int(o.group(1), 8) & 255]), m.group(1)))
  return headers


def _load_addresses(data, header):
  """The address of each loadable segment the header's program table names."""
  phoff, = struct.unpack_from("<Q", header, 32)
  phentsize, phnum = struct.unpack_from("<HH", header, 54)
  rows = [struct.unpack_from("<IIQQ", data, phoff + i * phentsize) for i in range(phnum)]
  return [vaddr for kind, _flags, _offset, vaddr in rows if kind == LOAD]


def test_the_arm64_image_loads_at_its_pinned_address(amk):
  data = amk.read_bytes()
  arm64 = [h for h in _headers(data) if struct.unpack_from("<H", h, 18)[0] == ARM64]
  if not arm64 and data.startswith(MAGIC):
    pytest.skip(f"{amk} is a single image for another architecture")
  assert arm64, f"{amk} carries no arm64 header"
  addresses = _load_addresses(data, arm64[0])
  assert addresses and min(addresses) == IMAGE_BASE, [hex(a) for a in addresses]
