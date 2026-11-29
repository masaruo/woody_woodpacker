*This project has been created as part of the 42 curriculum by athonda & mogawa.*

# woody_woodpacker

## Description

`woody_woodpacker` is a 64-bit ELF executable packer written in C and x86-64 assembly (NASM). Given an x86-64 little-endian ELF binary, it encrypts the executable code segment using the RC4 stream cipher and produces a new self-decrypting executable named `woody`.

When `./woody` is executed, control first transfers to an injected position-independent decryption stub. The stub dynamically computes the ASLR/PIE load bias at runtime, decrypts the encrypted segment in memory, writes `....WOODY....` followed by a newline to standard output via the `write(2)` syscall, and jumps to the original entry point (OEP) so the original program runs identically.

### Architecture and Packing Method

1. **ELF64 Parsing and Validation (`src/parser.c`)**:
   - Opens the input file with `O_RDONLY | O_NONBLOCK` (preventing hangs on FIFOs), queries its size via `lseek`, and maps it with `mmap(MAP_PRIVATE)`.
   - Validates the ELF64 header (`ELFMAG`, `ELFCLASS64`, `ELFDATA2LSB`, `EV_CURRENT`, `EM_X86_64`, `ET_EXEC` or `ET_DYN`, `e_phentsize == sizeof(Elf64_Phdr)`, and `0 < e_phnum < UINT16_MAX`).
   - Performs overflow-safe bounds checks on the Program Header Table (`e_phoff` and table size) and every `PT_LOAD` segment (`p_offset`/`p_filesz` within file size, `p_filesz <= p_memsz`, `p_vaddr + p_memsz` and `0x1000`-alignment overflow guards, and non-zero executable `p_filesz`).
   - Locates the executable `PT_LOAD` segment containing `e_entry` (marking it `PF_W` for in-place runtime decryption) and the highest virtual-address `PT_LOAD` segment, then computes page-aligned (`0x1000`) placement addresses (`stub_vaddr`, `stub_poffset`).
2. **Encryption (`src/rc4.c`)**:
   - Generates a 16-byte random alphanumeric key from `/dev/urandom` and prints it to standard output (`Key_value: <key>`).
   - Verifies that the target executable segment does not overlap the ELF header or Program Header Table, then encrypts its file-backed bytes in place using RC4 (KSA + PRGA).
3. **Decryption Stub and Direct Object Linking (`src/stub.s`, `src/rc4.s`, `obj/stub.o`)**:
   - Assembled directly into a relocatable ELF64 object (`nasm -f elf64 ./src/stub.s -o obj/stub.o`) exposing `stub_start` and `stub_end` symbols, and linked directly into `woody_woodpacker` without intermediate header generation or `xxd`.
   - Referenced in `src/inject.c` via `extern unsigned char stub_start[]` / `stub_end[]` (`size = stub_end - stub_start`) to copy the stub bytes directly into the packed output buffer, keeping `woody_woodpacker` completely self-contained with no runtime external file dependency.
   - Uses RIP-relative addressing to compute the runtime base address (`runtime_stub_addr - stub_vaddr`), reads decryption parameters from the appended metadata struct (`t_payload`), executes RC4 decryption in place, outputs `....WOODY....\n`, and jumps to `OEP + base_addr`.
4. **Binary Reconstruction and Resource Ownership (`src/inject.c`, `src/main.c`, `include/woody.h`)**:
   - Appends the decryption stub, metadata payload (`t_payload`), and a relocated Program Header Table extended with a new `PT_LOAD` (`PF_R | PF_W | PF_X`) entry covering all injected data.
   - Updates `PT_PHDR` (when present) to point to the relocated Program Header Table and updates `Elf64_Ehdr` (`e_entry`, `e_phoff`, `e_phnum`), then writes the final binary to `./woody`.
   - Consolidates all owned OS resources (`in_fd`, `out_fd`, `mmap`ped input `data`, and heap-allocated output buffer `woody`) into a single context struct (`t_ctx`) initialized with explicit sentinel values (`NO_FD`, `MAP_FAILED`, `NULL`). Pipeline stages propagate errors via `char const *` returns without calling `exit`, ensuring a single idempotent cleanup path (`destroy_ctx`) on both normal and error exits.

### Limitations

- Supports x86-64 (64-bit) ELF binaries only (`ET_EXEC` and PIE `ET_DYN`).
- Little-endian binaries only.
- Rejects executables whose executable `PT_LOAD` segment overlaps the ELF header or Program Header Table (including re-packing an already packed `woody` binary, whose injected `PT_LOAD` covers the relocated Program Header Table).

## Instructions

### Prerequisites

- Linux (x86-64)
- C compiler (`cc`) and GNU `make`
- `nasm` (Netwide Assembler)

### Compilation

Build the project from the repository root:

```bash
make
```

Additional `Makefile` targets:

```bash
make debug                    # Build with -ggdb -O0 -fsanitize=address,undefined
make valgrind                 # Build with -ggdb -O0 and run Valgrind (full leak & FD tracking)
make valgrind TARGET=<binary> # Run Valgrind against a custom target binary
make test                     # Rebuild with debug flags, pack resources/sample, and run ./woody
make clean                    # Remove object files and dependency files
make fclean                   # Remove object files, libft archive, woody_woodpacker, and woody
make re                       # Full clean rebuild
```

### Execution

Pack a 64-bit ELF executable and run the resulting `woody` binary:

```bash
./woody_woodpacker resources/sample
# Key_value: <16-char random key>

./woody
# ....WOODY....
# Hello, World!
```

## Resources

### References

- Dennis Andriesse, *Practical Binary Analysis: Build Your Own Linux Tools for Binary Instrumentation, Analysis, and Disassembly* (No Starch Press, 2018)
- *System V Application Binary Interface — AMD64 Architecture Processor Supplement*
- *Executable and Linking Format (ELF) Specification* and Linux manual pages (`elf(5)`, `mmap(2)`, `mprotect(2)`, `open(2)`, `lseek(2)`, `syscall(2)`)
- *NASM — The Netwide Assembler Documentation*
- RC4 Stream Cipher (Key-Scheduling Algorithm and Pseudo-Random Generation Algorithm)
- [Binutils & ELF64 Inspection Reference](docs/binutils.md)
- [Decryption Stub (`stub.s` / `rc4.s`) Internals (JA)](docs/assembly_stub.md)

### AI Usage

AI tooling was used during development for technical review and verification (ELF64 invariants, memory-safety checks, and System V AMD64 ABI analysis), conceptual explanations, and structuring this `README.md`. All core implementation, debugging, and design decisions were reviewed and verified by the author.
