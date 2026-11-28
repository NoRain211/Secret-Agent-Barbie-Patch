"""Function discovery and control-flow recovery.

The strong/weak seed idea and the switch-table recovery are adapted from
xboxrecomp's tools/recomp (MIT License, Copyright (c) 2026 sp00nz); this
implementation is written against a PE32 image and the simpler guest model in
native/DESIGN.md.

The front end gives us every absolute dword that points into ``.text`` (the
base-relocation table makes those discoverable, including vtables and
hand-written function-pointer tables), plus direct call targets found while
decoding.  From those seeds this module recovers, per function, the reachable
instruction stream, local jump-table arms and the set of direct/indirect
branch sites.

Two properties matter:

* **Code pointers are authoritative, jump-table entries are not.**  A switch
  table is a run of dwords in the image; its entries point into the middle of
  the function that owns it.  Seeding them as functions would lift each arm
  as a separate C function with its own ``ebp`` and flags, which is wrong.
  Decoding therefore follows a local indexed jump into its table, records the
  table bytes as data and treats the arms as local labels.

* **Only strong references may cut a function short.**  The entry point, a
  direct call target and a pointer stored outside ``.text`` (a vtable) are
  strong.  An address referenced from an instruction immediate or from a
  dword inside ``.text`` is weak: it may be a label.  A weak address that
  lies inside another function's instruction stream is dropped, and the
  owner re-decodes through it on the next pass.
"""

from __future__ import annotations

from bisect import bisect_left

from dataclasses import dataclass, field
from typing import Iterable, Optional

from .disasm import Disassembler, Instruction
from .pe import PEImage

#: Hard cap on a single function's decoded size.  The largest real function
#: in this image is well under 64 KiB; a bogus seed that decodes a whole
#: section is not a function.
MAX_FUNCTION_BYTES = 0x10000

#: A switch table must have at least this many entries.  One entry is a
#: coincidence, two are usually the last two slots of a larger table read from
#: the wrong base.
MIN_JUMP_TABLE_ENTRIES = 3

#: How far from an external (`.rdata`/`.data`) table an arm may sit.
MAX_EXTERNAL_TABLE_SPAN = 0x40000

#: A direct branch farther than this from the decoded body is a tail call, not
#: a local label.  MSVC's basic blocks are compact; the long jumps in this image
#: are adjustor/far-tail thunks (for example the incremental-link stubs near the
#: end of .text, which jump tens of kilobytes back into real functions).
LOCAL_JUMP_WINDOW = 0x2000

#: A function spread wider than this cannot be a real function.  The limit is
#: per instruction so that a function with many switch arms and its embedded
#: tables still passes.
MAX_FUNCTION_SPAN = 0x1000
MAX_SPAN_PER_INSTRUCTION = 48

#: A short stub whose branch leaves the stub by more than this is a thunk.
THUNK_JUMP_DISTANCE = 0x100


@dataclass
class FunctionCFG:
    start: int
    instructions: dict[int, Instruction] = field(default_factory=dict)
    leaders: set[int] = field(default_factory=set)
    #: table VA -> arm addresses
    jump_tables: dict[int, list[int]] = field(default_factory=dict)
    #: table entry data ranges (start_va, end_va) that are not code
    table_ranges: list[tuple[int, int]] = field(default_factory=list)
    # .text addresses read as data through a memory operand with a register
    # (e.g. a switch's byte index table, `mov al, [eax+table]`). Their
    # relocations make them look like code pointers, but they are not entries.
    data_refs: set[int] = field(default_factory=set)
    calls: set[int] = field(default_factory=set)
    tail_targets: set[int] = field(default_factory=set)
    bad_addresses: set[int] = field(default_factory=set)
    indirect_jumps: set[int] = field(default_factory=set)
    #: C++ catch continuations that resume inside this function.  They are
    #: labels here, entered by the host setjmp when the CRT jumps to them.
    resume_targets: set[int] = field(default_factory=set)

    @property
    def end(self) -> int:
        if not self.instructions:
            return self.start
        return max(i.end_address for i in self.instructions.values())

    @property
    def size(self) -> int:
        return self.end - self.start

    def byte_ranges(self) -> Iterable[tuple[int, int]]:
        for insn in self.instructions.values():
            yield (insn.address, insn.end_address)


@dataclass
class AnalysisStats:
    entry_va: int
    text_start: int
    text_end: int
    text_bytes: int
    reloc_code_values: int
    external_code_values: int
    text_code_values: int
    functions: int = 0
    instructions: int = 0
    covered_bytes: int = 0
    uncovered_bytes: int = 0
    table_bytes: int = 0
    jump_tables: int = 0
    jump_table_arms: int = 0
    dropped_seeds: int = 0
    rejected_functions: int = 0
    direct_calls: int = 0
    indirect_jumps: int = 0
    bad_decodes: int = 0
    decode_passes: int = 0
    coverage_percent: float = 0.0
    gaps: list[tuple[int, int]] = field(default_factory=list)
    bad_addresses: list[int] = field(default_factory=list)


class Analysis:
    """Seeded CFG recovery over a PE image."""

    def __init__(self, image: PEImage, *, verbose: bool = False):
        self.image = image
        self.disasm = Disassembler()
        self.verbose = verbose

        self.entry_va = image.entry_va
        self.text_start = image.text_start
        self.text_end = image.text_end
        # Decoding reads the same section hundreds of thousands of times;
        # keep one copy instead of walking the section table per instruction.
        self._text_bytes = image.text._raw[: image.text.virtual_size]
        # Capstone decoding is deterministic for a given VA, and the passes
        # below re-walk the same instructions.  Cache both hits and misses.
        self._insn_cache: dict[int, Optional[Instruction]] = {}

        # target VA -> set of relocation locations that contain it
        self.ref_locations: dict[int, set[int]] = {}
        self.external_refs: set[int] = set()
        self.text_refs: set[int] = set()
        for reloc in image.relocations:
            if not image.is_text(reloc.value):
                continue
            self.ref_locations.setdefault(reloc.value, set()).add(reloc.location_va)
            if image.is_text(reloc.location_va):
                self.text_refs.add(reloc.value)
            else:
                self.external_refs.add(reloc.value)

        self.strong_seeds: set[int] = {self.entry_va} | set(self.external_refs)
        self.weak_seeds: set[int] = set(self.text_refs)
        self.discovered_calls: set[int] = set()
        self.discovered_tails: set[int] = set()
        self.rejected: set[int] = set()
        self.table_ranges: list[tuple[int, int]] = []
        self.functions: dict[int, FunctionCFG] = {}
        self.dropped_seeds: set[int] = set()
        self.stats: Optional[AnalysisStats] = None
        # catch continuation VA -> function that owns it
        self.resume_owner: dict[int, int] = {}
        self._resume_by_owner: dict[int, set[int]] = {}

    # ── public API ──────────────────────────────────────────────────────
    def run(self) -> dict[int, FunctionCFG]:
        seeds = set(self.strong_seeds) | set(self.weak_seeds)
        strong = set(self.strong_seeds)
        table_ranges: list[tuple[int, int]] = []
        self.dropped_seeds = set()

        for pass_no in range(16):
            functions = self._decode_all(seeds, strong, table_ranges)
            calls = set()
            ranges: set[tuple[int, int]] = set()
            data_refs: set[int] = set()
            for cfg in functions.values():
                calls |= cfg.calls
                ranges.update(cfg.table_ranges)
                data_refs |= cfg.data_refs
            calls = {c for c in calls if self.image.is_text(c)}
            resume = self._find_resume_targets(functions, calls)
            merged = {c for c in resume if c not in calls and c not in self.discovered_tails}

            new_strong = set(strong) | calls | {
                t for t in self.discovered_tails if self.image.is_text(t)
            }
            new_table_ranges = sorted(ranges)
            if new_table_ranges:
                table_slots = {
                    address
                    for start, end in new_table_ranges
                    for address in range(start, end, 4)
                }
                # A pointer stored in a switch table is an arm, not a function
                # entry.  The owner inlined it because the table was detected;
                # keep direct call/tail targets, which are authoritative.
                new_strong = {
                    s
                    for s in new_strong
                    if s == self.entry_va
                    or s not in table_slots
                    or s in calls
                    or s in self.discovered_tails
                }
            # Start from every relocated candidate again: a seed dropped as
            # interior to a function that later proved bogus (data decoded as
            # code) must come back.
            candidates = set(seeds) | set(self.text_refs) | new_strong
            new_seeds = candidates - self._interior_weak(
                functions, new_strong, new_table_ranges, candidates
            )
            # Data read through a register-indexed operand is not a function,
            # unless something really calls or tail-jumps to it.
            not_entries = {
                d for d in data_refs
                if d != self.entry_va and d not in calls and d not in self.discovered_tails
            }
            new_strong -= not_entries | merged
            new_seeds = {
                s
                for s in new_seeds
                if self.image.is_text(s) and not self._in_ranges(s, new_table_ranges)
                and s not in not_entries and s not in merged
            } | new_strong

            stable = (
                new_seeds == seeds
                and new_strong == strong
                and new_table_ranges == table_ranges
                and resume == self.resume_owner
            )
            if self.verbose:
                print(
                    f"  pass {pass_no + 1}: seeds {len(new_seeds)} "
                    f"(strong {len(new_strong)}), functions {len(functions)}, "
                    f"call targets {len(calls)}, tables {len(new_table_ranges)}"
                    + (" [stable]" if stable else "")
                )
            seeds, strong, table_ranges = new_seeds, new_strong, new_table_ranges
            self._set_resume_owner(resume)
            self.discovered_calls = calls
            self._pass = pass_no + 1
            if stable:
                break

        # Final decode with the settled seed set, so the emitted CFGs are the
        # ones the drop decisions were based on.
        functions = self._decode_all(seeds, strong, table_ranges)
        functions = self._validate_functions(functions)
        self.strong_seeds = strong
        self.weak_seeds = seeds - strong
        self.table_ranges = table_ranges
        self.functions = functions
        self.stats = self._make_stats(functions)
        return functions

    def _validate_functions(
        self, functions: dict[int, FunctionCFG]
    ) -> dict[int, FunctionCFG]:
        """Reject seeds whose decoded body cannot be one real function.

        A dword in a data table, or a reloc that happens to name the middle of
        a function, decodes into a handful of instructions scattered across
        tens of kilobytes.  Such a body has no useful C translation: its
        branches point at data.  Dropping it is better than emitting it.
        """
        kept: dict[int, FunctionCFG] = {}
        for start, cfg in functions.items():
            span = cfg.end - start
            limit = max(
                MAX_FUNCTION_SPAN,
                len(cfg.instructions) * MAX_SPAN_PER_INSTRUCTION,
            )
            if start != self.entry_va and span > limit:
                self.rejected.add(start)
                continue
            kept[start] = cfg
        return kept

    # ── seeding helpers ─────────────────────────────────────────────────
    @staticmethod
    def _in_ranges(address: int, ranges: Iterable[tuple[int, int]]) -> bool:
        for start, end in ranges:
            if start <= address < end:
                return True
        return False

    def _interior_weak(
        self,
        functions: dict[int, FunctionCFG],
        strong: set[int],
        table_ranges: list[tuple[int, int]],
        seeds: set[int],
    ) -> set[int]:
        """Weak seeds that another function's instruction stream covers.

        A jump-table arm, or a pointer to a label inside a shared tail, is not
        a function.  Strong seeds are exempt: a direct call or a vtable entry
        is a real entry even when it aliases another body.
        """
        owner: dict[int, int] = {}
        for start, cfg in functions.items():
            for address in cfg.instructions:
                current = owner.get(address)
                if current is None or start < current:
                    owner[address] = start

        dropped: set[int] = set()
        for seed in seeds - strong:
            if self._in_ranges(seed, table_ranges):
                dropped.add(seed)
                continue
            covering = owner.get(seed)
            if covering is not None and covering != seed:
                dropped.add(seed)
        self.dropped_seeds |= dropped
        return dropped

    # ── decoding ────────────────────────────────────────────────────────
    def _decode_all(
        self,
        seeds: set[int],
        strong: set[int],
        table_ranges: list[tuple[int, int]],
    ) -> dict[int, FunctionCFG]:
        functions: dict[int, FunctionCFG] = {}
        for start in sorted(seeds):
            if not self.image.is_text(start):
                continue
            if start != self.entry_va and self._in_ranges(start, table_ranges):
                # A dword in a switch table is data, even if a stale
                # relocation also happened to name it.
                continue
            cfg = self._decode_function(start, seeds, strong, table_ranges)
            if cfg.instructions:
                functions[start] = cfg
        return functions

    def _decode_function(
        self,
        start: int,
        seeds: set[int],
        strong: set[int],
        table_ranges: list[tuple[int, int]],
    ) -> FunctionCFG:
        cfg = FunctionCFG(start=start)
        # (address, forced-local).  Jump-table arms and local branch targets
        # are forced: a weak seed at that address is a label, not a function.
        work: list[tuple[int, bool]] = [(start, True)]
        for target in self._resume_by_owner.get(start, ()):
            cfg.resume_targets.add(target)
            cfg.leaders.add(target)
            work.append((target, True))
        seen: set[int] = set()

        while work:
            address, forced = work.pop()
            if address in seen:
                continue
            seen.add(address)
            while True:
                if not self.image.is_text(address):
                    cfg.bad_addresses.add(address)
                    break
                if len(cfg.instructions) and address >= start + MAX_FUNCTION_BYTES:
                    cfg.bad_addresses.add(address)
                    break
                if address in cfg.instructions:
                    break
                if (
                    not forced
                    and address != start
                    and address in strong
                ):
                    # Control falls into another real function: stop here.
                    break
                if address != start and self._in_ranges(address, table_ranges):
                    break

                raw = self._text_bytes[address - self.text_start : address - self.text_start + 15]
                if not raw:
                    cfg.bad_addresses.add(address)
                    break
                if address in self._insn_cache:
                    insn = self._insn_cache[address]
                else:
                    insn = self.disasm.decode_one(raw, address)
                    self._insn_cache[address] = insn
                if insn is None:
                    cfg.bad_addresses.add(address)
                    break

                cfg.instructions[address] = insn
                mnemonic = insn.mnemonic
                nxt = insn.end_address
                if mnemonic not in ("lea", "call", "jmp") and not mnemonic.startswith("j"):
                    for op in insn.operands:
                        if (op.type == "mem" and (op.mem_base or op.mem_index)
                                and getattr(op, "mem_seg", None) not in ("fs", "gs")
                                and self.image.is_text(op.mem_disp & 0xFFFFFFFF)):
                            cfg.data_refs.add(op.mem_disp & 0xFFFFFFFF)

                if mnemonic == "call":
                    if insn.call_target is not None:
                        if self.image.is_text(insn.call_target):
                            cfg.calls.add(insn.call_target)
                    work.append((nxt, False))
                    break

                if mnemonic in ("jmp",):
                    if insn.jump_target is not None:
                        target = insn.jump_target
                        if target == start or target in cfg.instructions:
                            pass
                        elif self._is_external_strong(target, strong):
                            cfg.tail_targets.add(target)
                        elif self._looks_like_tail(start, insn.address, target, cfg):
                            cfg.tail_targets.add(target)
                            if self.image.is_text(target):
                                self.discovered_tails.add(target)
                        elif self.image.is_text(target):
                            cfg.leaders.add(target)
                            work.append((target, True))
                    else:
                        arms = self._detect_jump_table(insn, start, cfg)
                        if arms:
                            cfg.leaders.update(arms)
                            for arm in arms:
                                work.append((arm, True))
                        else:
                            cfg.indirect_jumps.add(insn.address)
                    break

                if self._is_conditional_branch(insn):
                    if insn.jump_target is not None:
                        target = insn.jump_target
                        if target == start or target in cfg.instructions:
                            pass
                        elif self._is_external_strong(target, strong):
                            cfg.tail_targets.add(target)
                        elif self._looks_like_tail(start, insn.address, target, cfg):
                            cfg.tail_targets.add(target)
                            if self.image.is_text(target):
                                self.discovered_tails.add(target)
                        elif self.image.is_text(target):
                            cfg.leaders.add(target)
                            work.append((target, True))
                    work.append((nxt, False))
                    break

                if mnemonic in ("ret", "retn", "retf", "lret"):
                    break
                if mnemonic in ("int3", "int1", "hlt", "ud2", "ud0", "lcall", "ljmp"):
                    break
                if mnemonic == "int":
                    # int 0x2d / 0x20 are debug / DOS calls; nothing follows in
                    # practice, and treating them as a terminator keeps the
                    # decoder out of the strings that usually follow.
                    break

                address = nxt

        return cfg

    def _is_external_strong(self, target: int, strong: set[int]) -> bool:
        """A branch target that belongs to another function."""
        return target in strong

    def _looks_like_tail(
        self, start: int, address: int, target: int, cfg: FunctionCFG
    ) -> bool:
        """Is a direct branch outside the function this seed is decoding?

        A target before the function cannot be a local label.  A target far
        beyond the code decoded so far is the shape MSVC gives an adjustor or
        incremental-link thunk: a short stub that adjusts a register and jumps
        to the real function, often tens of kilobytes away.  Local basic blocks
        stay close; splitting at the far target and lifting it as a function of
        its own is the only way to keep the stub's body from absorbing an
        unrelated function.
        """
        if target < start or not self.image.is_text(target):
            return True
        if target in cfg.instructions:
            return False
        if cfg.instructions:
            low = min(cfg.instructions)
            high = max(i.end_address for i in cfg.instructions.values())
        else:  # pragma: no cover - the start instruction is always decoded
            low = high = address
        distance = abs(target - high)
        if distance > LOCAL_JUMP_WINDOW:
            return True
        # Adjustor and incremental-link stubs are two to eight instructions
        # followed by a jump to the function they wrap.  Their target is often
        # only a few kilobytes away, inside the window above; without this a
        # two-instruction thunk absorbs the whole real function.
        if len(cfg.instructions) <= 8 and distance > THUNK_JUMP_DISTANCE:
            return True
        return target < low - LOCAL_JUMP_WINDOW

    @staticmethod
    def _is_conditional_branch(insn: Instruction) -> bool:
        m = insn.mnemonic
        if m in ("jecxz", "jcxz", "loop", "loope", "loopne", "loopz", "loopnz"):
            return True
        return m.startswith("j") and m not in ("jmp",)

    # ── jump tables ─────────────────────────────────────────────────────
    def _detect_jump_table(
        self,
        insn: Instruction,
        func_start: int,
        cfg: FunctionCFG,
    ) -> list[int]:
        if not insn.operands:
            return []
        op = insn.operands[0]
        if op.type != "mem" or op.mem_scale != 4 or op.mem_base:
            return []
        if getattr(op, "mem_seg", None) in ("fs", "gs"):
            return []
        table_va = op.mem_disp & 0xFFFFFFFF
        if not self.image.contains(table_va, 4):
            return []
        if self.image.is_text(table_va):
            upper = table_va
            lower = func_start
        else:
            lower = func_start
            upper = min(self.text_end, func_start + MAX_EXTERNAL_TABLE_SPAN)
        if upper <= lower:
            return []

        def read_entry(va: int) -> Optional[int]:
            if not self.image.contains(va, 4):
                return None
            value = self.image.read_u32(va)
            if not self.image.is_text(value):
                return None
            if not (lower <= value < upper):
                return None
            return value

        forward: list[int] = []
        forward_ranges: list[tuple[int, int]] = []
        address = table_va
        while len(forward) < 256:
            value = read_entry(address)
            if value is None:
                break
            forward.append(value)
            forward_ranges.append((address, address + 4))
            address += 4

        backward: list[int] = []
        backward_ranges: list[tuple[int, int]] = []
        address = table_va - 4
        while len(backward) < 256:
            value = read_entry(address)
            if value is None:
                break
            backward.append(value)
            backward_ranges.append((address, address + 4))
            address -= 4

        entries = list(reversed(backward)) + forward
        entry_ranges = list(reversed(backward_ranges)) + forward_ranges

        # MSVC's CRT memcpy indexes `[reg*4 + table - 4]`, so the displacement
        # is one slot past the first arm.  Retry from the next slot.
        if len(entries) < MIN_JUMP_TABLE_ENTRIES and forward:
            shifted_ranges: list[tuple[int, int]] = []
            shifted: list[int] = []
            address = table_va + 4
            while len(shifted) < 256:
                value = read_entry(address)
                if value is None:
                    break
                shifted.append(value)
                shifted_ranges.append((address, address + 4))
                address += 4
            if len(shifted) >= MIN_JUMP_TABLE_ENTRIES:
                entries = shifted
                entry_ranges = shifted_ranges

        min_entries = MIN_JUMP_TABLE_ENTRIES
        if self._has_byte_index_load(insn, cfg):
            # Two-level switch: the byte table maps each case to one of a few
            # arms, so the arm table can legitimately have two entries.
            min_entries = 2
        if len(entries) < min_entries:
            return []
        # A table whose entries all point at one place is a coincidence.
        if len(set(entries)) < 2:
            return []

        for start, end in entry_ranges:
            cfg.table_ranges.append((start, end))
        for arm in entries:
            cfg.leaders.add(arm)
        cfg.jump_tables[table_va] = entries
        return entries

    @staticmethod
    def _has_byte_index_load(insn: Instruction, cfg: FunctionCFG) -> bool:
        """True when a byte is loaded through a register-addressed table just
        before `insn` (`mov cl, [eax + idx]; jmp [ecx*4 + table]`)."""
        for address in range(insn.address - 1, insn.address - 32, -1):
            prev = cfg.instructions.get(address)
            if prev is None or len(prev.operands) < 2:
                continue
            dst, src = prev.operands[0], prev.operands[1]
            if (prev.mnemonic in ("mov", "movzx") and dst.type == "reg" and src.type == "mem"
                    and src.mem_size == 1 and (src.mem_base or src.mem_index)):
                return True
        return False

    # ── C++ catch continuations ─────────────────────────────────────────
    def _set_resume_owner(self, resume: dict[int, int]) -> None:
        self.resume_owner = resume
        by_owner: dict[int, set[int]] = {}
        for target, owner in resume.items():
            by_owner.setdefault(owner, set()).add(target)
        self._resume_by_owner = by_owner

    def _find_resume_targets(
        self, functions: dict[int, FunctionCFG], calls: set[int]
    ) -> dict[int, int]:
        """Map each C++ catch continuation to the function that owns it.

        MSVC compiles a catch block as a funclet that ends `mov eax, <resume>;
        ret`; the CRT then jumps to that address inside the function that holds
        the try.  The funclet is only reachable through the exception tables
        in data, and the resume address is only ever loaded as an immediate, so
        it would otherwise be taken for a function of its own.  The owner is
        the nearest ordinary function before the funclet.
        """
        funclets: dict[int, int] = {}  # resume VA -> funclet start
        for start, cfg in functions.items():
            if start not in self.external_refs or start in calls:
                continue
            by_end = {i.end_address: i for i in cfg.instructions.values()}
            for address, insn in cfg.instructions.items():
                if insn.mnemonic != "ret" or insn.operands:
                    continue
                prev = by_end.get(address)
                if (prev is None or prev.mnemonic != "mov" or len(prev.operands) != 2
                        or prev.operands[0].type != "reg" or prev.operands[0].reg != "eax"
                        or prev.operands[1].type != "imm"):
                    continue
                target = (prev.operands[1].imm or 0) & 0xFFFFFFFF
                if self.image.is_text(target) and target > start:
                    funclets.setdefault(target, start)

        funclet_starts = set(funclets.values())
        ordinary = sorted(s for s in functions if s not in funclet_starts and s not in funclets)
        resume: dict[int, int] = {}
        for target, funclet in funclets.items():
            index = bisect_left(ordinary, funclet)
            if index == 0:
                continue
            owner = ordinary[index - 1]
            # Another ordinary function between the owner and the resume
            # address means the owner does not extend that far.
            following = ordinary[index] if index < len(ordinary) else None
            if target - owner >= MAX_FUNCTION_BYTES or (following is not None and following <= target):
                continue
            resume[target] = owner
        return resume

    # ── reporting ───────────────────────────────────────────────────────
    def _make_stats(self, functions: dict[int, FunctionCFG]) -> AnalysisStats:
        covered = bytearray(self.text_end - self.text_start)
        instructions = 0
        tables = 0
        arms = 0
        bad = 0
        calls = 0
        indirect = 0
        table_bytes = 0
        bad_addresses: set[int] = set()
        for cfg in functions.values():
            instructions += len(cfg.instructions)
            tables += len(cfg.jump_tables)
            arms += sum(len(v) for v in cfg.jump_tables.values())
            bad += len(cfg.bad_addresses)
            bad_addresses.update(cfg.bad_addresses)
            calls += len(cfg.calls)
            indirect += len(cfg.indirect_jumps)
            for start, end in cfg.byte_ranges():
                lo = max(0, start - self.text_start)
                hi = min(len(covered), end - self.text_start)
                for i in range(lo, hi):
                    covered[i] = 1
            for start, end in cfg.table_ranges:
                table_bytes += end - start

        gaps: list[tuple[int, int]] = []
        i = 0
        while i < len(covered):
            if covered[i]:
                i += 1
                continue
            j = i
            while j < len(covered) and not covered[j]:
                j += 1
            gaps.append((self.text_start + i, j - i))
            i = j

        total = len(covered)
        covered_count = sum(covered)
        return AnalysisStats(
            entry_va=self.entry_va,
            text_start=self.text_start,
            text_end=self.text_end,
            text_bytes=total,
            reloc_code_values=len(self.ref_locations),
            external_code_values=len(self.external_refs),
            text_code_values=len(self.text_refs),
            functions=len(functions),
            instructions=instructions,
            covered_bytes=covered_count,
            uncovered_bytes=total - covered_count,
            table_bytes=table_bytes,
            jump_tables=tables,
            jump_table_arms=arms,
            dropped_seeds=len(self.dropped_seeds),
            rejected_functions=len(self.rejected),
            direct_calls=calls,
            indirect_jumps=indirect,
            bad_decodes=bad,
            decode_passes=getattr(self, "_pass", 1),
            coverage_percent=(covered_count * 100.0 / total) if total else 0.0,
            gaps=gaps,
            bad_addresses=sorted(bad_addresses),
        )
