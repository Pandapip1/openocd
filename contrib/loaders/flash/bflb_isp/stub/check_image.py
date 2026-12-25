#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import collections
import re
import sys

EF_BASE = 0x40007000
EF_END = 0x40008000
EF_READ_FUNCS = {"hal_read32", "hal_read8"}
ROM_EF_SLOTS = {49, 50, 51, 52, 53, 54, 55}

Policy = collections.namedtuple("Policy", "rom_slots rom_ef_slots write_windows")

STUB_POLICY = Policy(
	rom_slots={34, 51, 88, 92, 93, 98, 99, 103, 105, 110, 111, 113, 114, 118, 133, 147, 158},
	rom_ef_slots={51},
	write_windows=[("the USB block", 0x4000D800, 0x4000E000)])
HAL_FUNCS = {"hal_read32", "hal_write32", "hal_read8", "hal_rom_api"}
CALLEE_SAVED = {"sp", "gp", "tp"} | {"s%d" % i for i in range(12)}
ABI_NAMES = {"x0": "zero", "fp": "s0"}

FUNC_RE = re.compile(r"^([0-9a-f]+) <([^>]+)>:$")
INSN_RE = re.compile(r"^\s*([0-9a-f]+):\s+[0-9a-f]+\s+(\S+)\s*(.*)$")
STORES = {"sw", "sh", "sb", "c.sw", "c.swsp"}
BRANCHES = {"beq", "bne", "blt", "bge", "bltu", "bgeu", "beqz", "bnez", "blez", "bgez", "bltz", "bgtz",
	"j", "jal", "c.j", "c.beqz", "c.bnez", "bgt", "ble", "bgtu", "bleu"}


def reg(name):
	return ABI_NAMES.get(name, name)


def parse(path):
	funcs = {}
	cur = None
	for line in open(path):
		m = FUNC_RE.match(line.strip())
		if m:
			cur = m.group(2)
			funcs[cur] = []
			continue
		m = INSN_RE.match(line)
		if m and cur:
			ops = [o.strip() for o in m.group(3).split("#")[0].split(",") if o.strip()]
			funcs[cur].append((int(m.group(1), 16), m.group(2), ops))
	return funcs


def imm(text):
	return int(text, 0)


def mem_operand(op):
	m = re.match(r"(-?(?:0x)?[0-9a-f]+)\((\w+)\)", op)
	return (imm(m.group(1)), reg(m.group(2))) if m else (None, None)


def single_defs(insns):
	defs = {}
	for _, mn, ops in insns:
		if ops and mn not in STORES and mn not in BRANCHES and not mn.startswith("call"):
			defs.setdefault(reg(ops[0]), []).append((mn, ops))
	return defs


def check_function(name, insns, errors, slots, policy):
	targets = set()
	for _, mn, ops in insns:
		if mn in BRANCHES and ops:
			try:
				targets.add(int(ops[-1].split()[0], 16))
			except ValueError:
				pass
	const = {}
	stable = {}
	for r, ds in single_defs(insns).items():
		if r in CALLEE_SAVED and len(ds) == 1 and ds[0][0] in ("lui", "c.lui"):
			stable[r] = imm(ds[0][1][1]) << 12
	pending_ef = {}
	for addr, mn, ops in insns:
		if addr in targets:
			const = {}
		known = dict(stable)
		known.update(const)
		if mn in ("lui", "c.lui"):
			const[reg(ops[0])] = (imm(ops[1]) << 12) & 0xffffffff
		elif mn in ("addi", "c.addi") and len(ops) == 3 and reg(ops[1]) in known:
			const[reg(ops[0])] = (known[reg(ops[1])] + imm(ops[2])) & 0xffffffff
		elif mn == "c.addi" and len(ops) == 2 and reg(ops[0]) in known:
			const[reg(ops[0])] = (known[reg(ops[0])] + imm(ops[1])) & 0xffffffff
		elif mn in ("li", "c.li"):
			const[reg(ops[0])] = imm(ops[1]) & 0xffffffff
		elif mn in ("mv", "c.mv") and reg(ops[1]) in known:
			const[reg(ops[0])] = known[reg(ops[1])]
		elif mn in STORES:
			off, base = mem_operand(ops[1])
			if base in known and EF_BASE <= (known[base] + off) & 0xffffffff < EF_END:
				errors.append("%s+%x: store to eFuse block 0x%08x" % (name, addr, known[base] + off))
		elif mn in ("call", "jal") or mn.startswith("call"):
			callee = ops[-1].split("<")[-1].rstrip(">") if ops else ""
			a0 = known.get("a0")
			if callee == "hal_write32":
				if a0 is None:
					errors.append("%s+%x: hal_write32 with an address the check cannot resolve" % (name, addr))
				elif not any(lo <= a0 < hi for _, lo, hi in policy.write_windows):
					errors.append("%s+%x: hal_write32 to 0x%08x outside %s" % (name, addr, a0,
						", ".join(w for w, _, _ in policy.write_windows)))
			if callee == "hal_rom_api":
				if a0 is None:
					errors.append("%s+%x: ROM API slot the check cannot resolve" % (name, addr))
				else:
					slots.add(a0)
			if a0 is not None and EF_BASE <= a0 < EF_END and callee not in EF_READ_FUNCS:
				errors.append("%s+%x: eFuse address passed to %s" % (name, addr, callee))
			const = {r: v for r, v in const.items() if r in CALLEE_SAVED}
		elif ops and mn not in BRANCHES:
			const.pop(reg(ops[0]), None)


def main(path, policy):
	funcs = parse(path)
	errors = []
	slots = set()
	for name, insns in funcs.items():
		if name in HAL_FUNCS:
			continue
		check_function(name, insns, errors, slots, policy)
	for s in sorted(slots - policy.rom_slots):
		errors.append("ROM API slot %d is not in the allowlist" % s)
	for s in sorted((slots & ROM_EF_SLOTS) - policy.rom_ef_slots):
		errors.append("eFuse ROM API slot %d is used" % s)
	for e in errors:
		print("check_image: " + e, file=sys.stderr)
	if errors:
		sys.exit(1)
	print("check_image: ok, ROM API slots used: %s" % sorted(slots))


if __name__ == "__main__":
	main(sys.argv[1], STUB_POLICY)
