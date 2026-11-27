*This project has been created as part of the 42 curriculum by athonda && mogawa.*

# woody_woodpacker

## Description

`woody_woodpacker` is a 64-bit ELF executable packer written in C and x86-64 assembly (NASM). Given an x86-64 little-endian ELF binary, it encrypts the executable code segment using the RC4 stream cipher and produces a new self-decrypting executable named `woody`.

When `./woody` is executed, control first transfers to an injected position-independent decryption stub. The stub dynamically computes the ASLR/PIE load bias at runtime, decrypts the encrypted segment in memory, writes `....WOODY....` followed by a newline to standard output via the `write(2)` syscall, and jumps to the original entry point (OEP) so the original program runs identically.

### Architecture and Packing Method

1. **ELF64 Parsing (`src/parser.c`)**:
   - Maps the input binary with `mmap(MAP_PRIVATE)` and validates the ELF64 header (`ELFMAG`, `ELFCLASS64`, `ELFDATA2LSB`, `EM_X86_64`, `ET_EXEC` or `ET_DYN`).
   - Scans the Program Header Table to locate the executable `PT_LOAD` segment containing `e_entry` (marking it `PF_W` for in-place runtime decryption) and the highest virtual-address `PT_LOAD` segment.
   - Computes page-aligned (`0x1000`) placement addresses (`stub_vaddr`, `stub_poffset`) for the injected payload.
2. **Encryption (`src/rc4.c`)**:
   - Generates a 16-byte random alphanumeric key from `/dev/urandom` and prints it to standard output (`Key_value: <key>`).
   - Verifies that the target executable segment does not overlap the ELF header or Program Header Table, then encrypts its file-backed bytes in place using RC4 (KSA + PRGA).
3. **Decryption Stub (`src/stub.s`, `src/rc4.s`)**:
   - Assembled as a flat position-independent binary (`nasm -f bin`) and embedded into the C build via `xxd -i` (`obj/stub.h`).
   - Uses RIP-relative addressing to compute the runtime base address (`runtime_stub_addr - stub_vaddr`), reads decryption parameters from the appended metadata struct (`t_payload`), executes RC4 decryption in place, outputs `....WOODY....\n`, and jumps to `OEP + base_addr`.
4. **Binary Reconstruction (`src/inject.c`, `src/main.c`)**:
   - Appends the decryption stub, metadata payload (`t_payload`), and a relocated Program Header Table extended with a new `PT_LOAD` (`PF_R | PF_W | PF_X`) entry covering all injected data.
   - Updates `PT_PHDR` (when present) to point to the relocated Program Header Table and updates `Elf64_Ehdr` (`e_entry`, `e_phoff`, `e_phnum`), then writes the final binary to `./woody`.

### Limitations

- Supports x86-64 (64-bit) ELF binaries only (`ET_EXEC` and PIE `ET_DYN`).
- Little-endian binaries only.
- Rejects executables whose executable `PT_LOAD` segment overlaps the ELF header or Program Header Table.

## Instructions

### Prerequisites

- Linux (x86-64)
- C compiler (`cc`) and GNU `make`
- `nasm` (Netwide Assembler)
- `xxd`

### Compilation

Build the project from the repository root:

```bash
make
```

Additional `Makefile` targets:

```bash
make debug     # Build with -ggdb -O0 -fsanitize=address,undefined
make valgrind  # Build with -ggdb -O0 (for Valgrind)
make test      # Rebuild with debug flags, pack resources/sample, and run ./woody
make clean     # Remove object files and generated stub headers
make fclean    # Remove object files, libft archive, woody_woodpacker, and woody
make re        # Full clean rebuild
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

- *System V Application Binary Interface — AMD64 Architecture Processor Supplement*
- *Executable and Linking Format (ELF) Specification* and Linux manual pages (`elf(5)`, `mmap(2)`, `mprotect(2)`, `open(2)`, `lseek(2)`, `syscall(2)`)
- *NASM — The Netwide Assembler Documentation*
- RC4 Stream Cipher (Key-Scheduling Algorithm and Pseudo-Random Generation Algorithm)

### AI Usage

AI tooling was used during development for technical review and verification (ELF64 invariants, memory-safety checks, and System V AMD64 ABI analysis), conceptual explanations, and structuring this `README.md`. All core implementation, debugging, and design decisions were reviewed and verified by the author.
