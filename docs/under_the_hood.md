# Linux ELF64 起動シーケンスと `e_entry` 前後の実行ライフサイクル

`woody_woodpacker` のような `e_entry` フック型パッカーの正当性と制約は、「OS カーネルおよび動的リンカ（`ld-linux-x86-64.so.2`）が `e_entry` へ制御を渡す**前**に何を参照・実行するか」と「`e_entry` 遷移**後**に何が実行されるか」の境界によって決定される。

本稿では、`execve(2)` から `main()`・`exit()` に至る全工程を時系列で整理し、各 ELF セグメント／セクションが暗号化可能・不能となる根拠を明示する。

---

## 1. 全体タイムライン（動的リンク ELF64 バイナリ）

```text
execve("./woody", argv, envp)
  │
  ▼ [Phase 1: Linux カーネル — fs/binfmt_elf.c: load_elf_binary]
  │  1. Elf64_Ehdr (0..64) と Program Header Table (e_phoff) を平文で読込・検証
  │  2. PT_INTERP のパス文字列を読込・動的リンカ (ld.so) を open
  │  3. PT_GNU_STACK / PT_NOTE (PT_GNU_PROPERTY) を解釈
  │  4. 本体および ld.so の全 PT_LOAD セグメントを mmap（PIE は ASLR バイアス適用）
  │  5. 初期スタック構築（argc, argv, envp, auxv: AT_PHDR, AT_ENTRY, AT_BASE 等）
  │  6. 動的バイナリなら ld.so のエントリへ遷移（※ 静的バイナリは直接 AT_ENTRY へ）
  │
  ▼ [Phase 2: 動的リンカ (ld.so) — _dl_start → dl_main → _dl_start_user]  ◀── e_entry より前
  │  1. ld.so 自身の自己再配置 (_dl_start)
  │  2. AT_PHDR と PT_PHDR.p_vaddr の差分から本体のロードベース (l_addr) を算出
  │  3. 本体の PT_DYNAMIC (.dynamic) を解析（DT_NEEDED, .dynsym, .dynstr, .rela.* 等）
  │  4. 依存共有ライブラリ (libc.so.6 等) を再帰的に探索・mmap
  │  5. 再配置処理 (_dl_relocate_object):
  │     - R_X86_64_RELATIVE / GLOB_DAT / 64 等のデータ・GOT 再配置
  │     - Full RELRO (BIND_NOW) 環境では全 PLT/GOT 関数シンボルをここで即時解決
  │     - ★ R_X86_64_IRELATIVE (IFUNC) のリゾルバ関数をここで呼び出し実行
  │  6. PT_TLS (.tdata) から初期スレッド用 TLS 領域を割当・複製し %fs を設定
  │  7. PT_GNU_RELRO 領域へ mprotect(..., PROT_READ) を発行し書込権限を剥奪
  │  8. 初期化関数群の実行 (_dl_init):
  │     - ★ 本体の DT_PREINIT_ARRAY（存在する場合のみ）を実行
  │     - 依存共有ライブラリ群 (libc.so.6, libstdc++.so.6 等) の DT_INIT / DT_INIT_ARRAY を実行
  │     - ※ 本体の DT_INIT / DT_INIT_ARRAY はここでは実行されない（スキップされる）
  │  9. rdx = &_dl_fini を設定し、AT_ENTRY (= e_entry = stub_start) へジャンプ
  │
  ═══════════════════════════ e_entry 境界 ═══════════════════════════
  │
  ▼ [Phase 3: woody 復号スタブ — src/stub.s: stub_start]                 ◀── ここから woody が実行
  │  1. RIP 相対で自身の実行時アドレスを取得し load_bias を算出
  │  2. RC4 により暗号化済み実行セグメントをメモリ上でインプレース復号
  │  3. write(2) システムコールで "....WOODY....\n" を標準出力へ出力（libc 非依存）
  │  4. rdx (_dl_fini) と rsp (argc/argv/envp/auxv) を保持したまま OEP (_start) へ jmp
  │
  ▼ [Phase 4: 元バイナリの C ランタイム — _start → __libc_start_main]    ◀── e_entry より後
  │  1. _start (crt1.o) が rdx, argc, argv, main アドレス等を引数に __libc_start_main を呼出
  │  2. __libc_start_main がプロセス単位の libc 初期化を実施:
  │     - __environ, __progname, auxv 由来設定, stdio/malloc/locale/stack guard 等の確立
  │     - atexit への rtld_fini (_dl_fini) 登録
  │  3. call_init() により「本体バイナリ」の DT_INIT (.init) および
  │     DT_INIT_ARRAY (__attribute__((constructor)), C++ グローバルコンストラクタ) を実行
  │  4. main(argc, argv, envp) を呼び出し
  │  5. 戻り値で exit() → atexit ハンドラ → 本体の DT_FINI_ARRAY / DT_FINI → _dl_fini
```

---

## 2. 共有ライブラリの解決と `libc` 初期化の正確な分界

「動的ライブラリの解決は `e_entry` の前だが、`libc` の初期化は後か」という問いに対しては、`libc` の初期化を **2 層（共有ライブラリ層とプロセス実行環境層）** に分離して理解する必要がある。

1. **`e_entry` より前（Phase 2: `ld.so`）で完了する処理**:
   * **共有ライブラリの探索・`mmap` 展開**（`libc.so.6` を含む全 `DT_NEEDED`）。
   * **シンボル解決と GOT 再配置**（現代の Ubuntu 既定である Full RELRO / `BIND_NOW` では、`printf` 等の関数アドレス解決もすべてここで完了する。Lazy binding 環境では初回呼出時に `_dl_runtime_resolve` が解決する）。
   * **TLS（`%fs`）の初期設定**および **`PT_GNU_RELRO` の読取専用化**。
   * **共有ライブラリ自身（`libc.so.6` 等）の ELF ライブラリ初期化**（`_dl_init` による共有ライブラリ側の `DT_INIT` / `DT_INIT_ARRAY`）。
2. **`e_entry` より後（Phase 4: `_start` → `__libc_start_main`）で行われる処理**:
   * **プロセス固有の C ランタイム初期化**（`argc`/`argv`/`envp` の取り込み、`__environ`・`__progname`・終了ハンドラ `rtld_fini` の登録、プロセス起動に伴う `libc` 実行環境の最終確立）。
   * **本体バイナリ側のコンストラクタ実行**（`DT_INIT`（`.init`）および `DT_INIT_ARRAY`（`__attribute__((constructor))` や C++ 静的オブジェクトのコンストラクタ））。
   * **`main()` の呼び出しおよび `exit()` 終了処理**。

この分界があるため、本体バイナリの `.init` や `__attribute__((constructor))` を含む実行コード（`.text` 等）は `e_entry` より前には実行されず、`woody` の復号スタブ（Phase 3）による復号後に `__libc_start_main` から正常に実行される。

> [!NOTE]
> 静的リンクバイナリ（`PT_INTERP` を持たない ELF）では Phase 2 が存在しないため、カーネル（Phase 1）から直接 `AT_ENTRY`（`stub_start`）へ制御が渡り、復号後に OEP の `_start` が静的リンク版 `__libc_start_main` を呼び出して TLS・I/O・コンストラクタ初期化を行う。

---

## 3. パッカーの暗号化対象と `e_entry` 前参照物の衝突マトリクス

Phase 1・Phase 2 でカーネルまたは `ld.so` がアクセス・実行・権限変更する領域が暗号化対象（現行の `woody_woodpacker` では OEP を含む実行可能 `PT_LOAD` セグメント全体）に含まれていると、`stub_start` へ到達する前に破綻するか、復号書き込み時に SIGSEGV する。

| ELF 要素 | アクセス主体とタイミング | 暗号化対象に含めた場合の障害機序 | 現行パッカーでの扱い |
| :--- | :--- | :--- | :--- |
| **`Elf64_Ehdr`** | Phase 1（カーネル） | マジック・ヘッダ破損により `execve` 失敗 | `is_header_overlap` で拒否 |
| **Program Header Table** | Phase 1（カーネル）・Phase 2（`ld.so`） | セグメント配置や `AT_PHDR` 解釈が破綻。また `inject.c` が暗号化済み Phdr を複製してしまう | `is_header_overlap` で拒否 |
| **`PT_INTERP`** | Phase 1（カーネル） | 動的リンカパスが文字化けし `ENOENT` で起動不能 | 未検査（重複時は起動失敗） |
| **`PT_DYNAMIC`** (`.dynamic`) | Phase 2（`ld.so`） | `DT_NEEDED` / `.dynsym` / `.rela.*` のポインタが破壊され `ld.so` が **SIGSEGV** | 未検査（`resources/woody` 等で SIGSEGV 再現） |
| **`PT_GNU_RELRO`** | Phase 2（`ld.so`） | `e_entry` 到達前に `mprotect(PROT_READ)` で `PF_W` が剥奪され、スタブのインプレース復号書込で **SIGSEGV** | 未検査（重複時は SIGSEGV） |
| **`PT_TLS`** (`.tdata`) | Phase 2（`ld.so`） | 暗号化バイト列が初期スレッドの TLS 変数初期値として展開され元挙動が破壊される | 未検査（重複時は挙動破損） |
| **動的メタデータ** (`.dynsym`, `.dynstr`, `.gnu.hash`, `.rela.*`) | Phase 2（`ld.so`） | 2 セグメント ELF（`-Wl,-z,noseparate-code`）では先頭 `PT_LOAD` に `.text` と同居する。暗号化すると `ld.so` が **SIGSEGV** | 先頭 `PT_LOAD` が `p_offset == 0` のため `Ehdr` 重複として間接拒否 |
| **IFUNC リゾルバ** (`R_X86_64_IRELATIVE`) | Phase 2（`ld.so`） | 再配置中に `ld.so` が本体 `.text` 内のリゾルバ関数を直接呼び出すため **SIGILL / SIGSEGV** | `e_entry` フック方式の構造的制約 |
| **`DT_PREINIT_ARRAY`** | Phase 2（`ld.so`） | `_dl_init` が `e_entry` 前に本体内関数を呼び出すため **SIGILL / SIGSEGV** | 通常バイナリでは稀（ASan 等）。構造的制約 |
| **`.init`, `.plt`, `.text`, `.fini`**（通常関数・`ctor`/`dtor`） | Phase 4（`e_entry` 後） | `stub_start` が復号してから実行されるため正常動作 | **安全に暗号化可能** |

---

## 4. `woody` の設計要件との対応

1. **`PT_PHDR` の再配置更新が必須である理由（[src/inject.c](../src/inject.c)）**:
   Phase 1 でカーネルが `e_phoff` を包含する `PT_LOAD` から `AT_PHDR` を算出し、Phase 2 で `ld.so` が `l_addr = AT_PHDR - PT_PHDR.p_vaddr` として PIE の ASLR ベースアドレスを求める。Program Header Table を新規 `PT_LOAD` 内へ移動した際、`PT_PHDR` の `p_offset` / `p_vaddr` / `p_filesz` / `p_memsz` を連動更新しなければ、Phase 2 の `l_addr` 算出が破綻し `ld.so` がクラッシュする。
2. **`stub.s` が `rdx` と `rsp` を保存する理由（[src/stub.s](../src/stub.s)）**:
   Phase 2 末尾で `ld.so`（`_dl_start_user`）が `rdx` に `_dl_fini` の関数ポインタを設定し、`rsp` が `argc`/`argv`/`envp`/`auxv` の先頭を指す状態で `stub_start` へ遷移する。Phase 4 の `_start`（`crt1.o`）はこの `rdx` と `rsp` をそのまま `__libc_start_main` へ引き渡すため、スタブは `rdx` と `rsp` を破壊せずに OEP へジャンプする必要がある。
3. **`stub.s` が `printf` ではなく `write(2)` システムコールを直接発行する理由**:
   Phase 3 の時点で `libc.so.6` 自体はメモリ上へマップ済みだが、プロセス側の C ランタイム（`__libc_start_main` による `stdio` バッファ初期化等）が未完了であり、かつスタブは元バイナリの GOT/PLT へ依存せず独立した位置独立コード（PIC）として動作する必要があるため、`syscall` 命令で直接 `write(1, "....WOODY....\n", 14)` を発行する設計となっている。
