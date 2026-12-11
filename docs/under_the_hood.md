# Linux ELF64 起動シーケンスと `e_entry` 前後の実行ライフサイクル

`woody_woodpacker` のような `e_entry` フック型パッカーの正当性と制約は、「OS カーネルおよび動的リンカ（`ld-linux-x86-64.so.2`）が `e_entry` へ制御を渡す**前**に何を参照・実行するか」と「`e_entry` 遷移**後**に `int main()` へ到達するまでに何が実行されるか」の境界によって決定される。

本稿では、シェルからの `execve(2)` 発行を起点とし、カーネルによる ELF ロード、動的リンカによる再配置・初期化、`woody` 復号スタブ、C ランタイム（`_start` → `__libc_start_main`）を経て `int main(int argc, char **argv, char **envp)` へ制御が到達するまでの全工程を時系列かつ構造的に記述し、各 ELF 要素が暗号化可能・不能となる根拠を明示する。

---

## 1. 全体タイムライン（動的リンク ELF64 バイナリ）

```text
シェル: fork(2) / clone(2) → execve("./woody", argv, envp)
  │
  ▼ [Phase 0: システムコール境界 — fs/exec.c: do_execveat_common → search_binary_handler]
  │  1. linux_binprm 構築、実行ファイル先頭バイト（0x7f 'E' 'L' 'F'）から elf_format を選択
  │
  ▼ [Phase 1: Linux カーネル — fs/binfmt_elf.c: load_elf_binary]
  │  1. Elf64_Ehdr (0..64) と Program Header Table (e_phoff) を平文で読込・検証
  │  2. PT_INTERP のパス文字列を読込・動的リンカ (ld.so) を open
  │  3. PT_GNU_STACK / PT_NOTE (PT_GNU_PROPERTY) を解釈
  │  4. 旧アドレス空間を破棄し、本体および ld.so の全 PT_LOAD セグメントを mmap（PIE は ASLR 適用）
  │  5. 初期スタック構築（argc, argv, envp, auxv: AT_PHDR, AT_ENTRY, AT_BASE, AT_RANDOM 等）
  │  6. start_thread() で動的バイナリなら ld.so のエントリへ遷移（※ 静的バイナリは直接 AT_ENTRY へ）
  │
  ▼ [Phase 2: 動的リンカ (ld.so) — _start → _dl_start → dl_main → _dl_start_user]  ◀── e_entry より前
  │  1. ld.so 自身のブートストラップ自己再配置 (_dl_start)
  │  2. AT_PHDR と PT_PHDR.p_vaddr の差分から本体のロードベース (l_addr) を算出
  │  3. 本体の PT_DYNAMIC (.dynamic) を解析（DT_NEEDED, .dynsym, .dynstr, .rela.* 等）
  │  4. vDSO・LD_PRELOAD・依存共有ライブラリ (libc.so.6 等) を再帰的に探索・mmap
  │  5. 再配置処理 (_dl_relocate_object):
  │     - R_X86_64_RELATIVE / GLOB_DAT / 64 / COPY 等のデータ・GOT 再配置
  │     - Full RELRO (BIND_NOW) 環境では全 PLT/GOT 関数シンボルをここで即時解決
  │     - ★ R_X86_64_IRELATIVE (IFUNC) のリゾルバ関数をここで呼び出し実行
  │  6. PT_TLS (.tdata / .tbss) から初期スレッド用 TLS / TCB を構築し %fs・スタックカナリアを設定
  │  7. PT_GNU_RELRO 領域へ mprotect(..., PROT_READ) を発行し書込権限を剥奪
  │  8. 初期化関数群の実行 (_dl_init):
  │     - ★ 本体の DT_PREINIT_ARRAY（存在する場合のみ）を実行
  │     - 依存共有ライブラリ群 (libc.so.6, libstdc++.so.6 等) の DT_INIT / DT_INIT_ARRAY を実行
  │     - ※ 本体の DT_INIT / DT_INIT_ARRAY はここでは実行されない（スキップされる）
  │  9. rdx = &_dl_fini を設定し、rsp (= argc) を維持して AT_ENTRY (= e_entry = stub_start) へ jmp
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
  │  1. _start (crt1.o / Scrt1.o) が rbp=0・rsp 16B 整列のうえ __libc_start_main を呼出
  │  2. __libc_start_main がプロセス単位の libc 初期化を実施:
  │     - envp / auxv の特定、__environ・__progname・__libc_stack_end 等の確立
  │     - __cxa_atexit への rtld_fini (_dl_fini) 登録
  │  3. call_init() により「本体バイナリ」の DT_INIT (.init) および
  │     DT_INIT_ARRAY (__attribute__((constructor)), C++ グローバルコンストラクタ) を実行
  │  4. __libc_start_call_main() がアンワインド基盤を設定し main(argc, argv, envp) を呼出
  │
  ═══════════════════════════ int main() ═══════════════════════════
  │
  ▼ [参考: 終了シーケンス]
     main() の戻り値で exit() → atexit / __cxa_atexit → 本体 DT_FINI_ARRAY / DT_FINI
     → _dl_fini（共有ライブラリのデストラクタ）→ stdio フラッシュ → exit_group(2)
```

---

## 2. `execve(2)` から `int main()` までの詳細シーケンス

### 2.1 Phase 0: シェルから `execve(2)` 発行・フォーマット判別まで

ユーザがシェル上で `./woody arg1` を実行すると、シェルは子プロセスを `fork(2)`（内部的には `clone(2)`）で生成し、子プロセス内で実行ファイルパス・引数配列・環境変数配列を渡して `execve("./woody", argv, envp)` を発行する。

1. **システムコール突入（`fs/exec.c`）**:
   x86-64 では `syscall` 命令によりカーネルの `__x64_sys_execve` → `do_execve` → `do_execveat_common` へ遷移する。カーネルは `struct linux_binprm` を確保し、実行ファイルを `do_open_execat()` でオープン（実行権限・通常ファイル性・マウントオプション `noexec` 等を検査）した上で、引数文字列と環境変数文字列を新規プロセス用の仮スタックページ群へコピーする。
2. **バイナリ形式ハンドラの選択（`bprm_execve` → `search_binary_handler`）**:
   カーネルは実行ファイルの先頭バイト列（`BINPRM_BUF_SIZE`、現行カーネルでは 256 バイト）を `bprm->buf` に読み込み、登録済みのバイナリ形式ハンドラ（`elf_format`, `script_format` (`#!`), `misc_format` 等）を順次試行する。先頭 4 バイトが `0x7f, 'E', 'L', 'F'` に一致することで `elf_format` のハンドラである `load_elf_binary()`（`fs/binfmt_elf.c`）が呼び出される。

---

### 2.2 Phase 1: Linux カーネルによる ELF ロードとプロセス空間構築（`load_elf_binary`）

`load_elf_binary()` は ELF64 バイナリを解析し、旧プロセスのアドレス空間を完全に置換して実行可能な仮想メモリ空間と初期スタックを構築する。

#### 1. ELF ヘッダと Program Header Table の検証・読込
* `bprm->buf` の先頭 64 バイトを `Elf64_Ehdr` として検査する（`e_ident`, `e_type` が `ET_EXEC` または `ET_DYN`, `e_machine == EM_X86_64`, `e_phentsize == sizeof(Elf64_Phdr)`）。
* `e_phoff` と `e_phnum` に基づき、Program Header Table 全エントリ（`Elf64_Phdr[]`）をカーネルメモリへ読み込む（`load_elf_phdrs()`）。カーネルは実行時にセクションヘッダ（`e_shoff` / `Elf64_Shdr`）を一切参照しない。

#### 2. `PT_INTERP`・`PT_GNU_STACK`・`PT_GNU_PROPERTY` の解析
Program Header Table を走査し、ロード方針を決定するメタセグメントを処理する。
* **`PT_INTERP`**: 動的リンクバイナリでは動的リンカのパス文字列（x86-64 Linux では通常 `/lib64/ld-linux-x86-64.so.2`）が格納されている。カーネルはこの文字列をファイルから読み込み、`open_exec()` で動的リンカ本体を開いてその `Elf64_Ehdr` と Program Header Table も読み込む。
* **`PT_GNU_STACK`**: `p_flags` に `PF_X` が含まれるか否かでユーザスタックの実行権限（NX ビットの有効化、`READ_IMPLIES_EXEC` パーソナリティ）を決定する。`src/stub.s` 末尾に `section .note.GNU-stack noalloc noexec nowrite progbits` を置くのは、不要な実行可能スタック指定をリンカに生成させないためである。
* **`PT_NOTE` / `PT_GNU_PROPERTY`**: Intel CET（IBT: Indirect Branch Tracking、SHSTK: Shadow Stack）等のハードウェアセキュリティ属性（`GNU_PROPERTY_X86_FEATURE_1_AND`）を解釈し、対応環境で制御フロー保護を有効化する。

#### 3. アドレス空間の切替とユーザスタック確保
* **`begin_new_exec(bprm)`**（不可逆点 / Point of No Return）: 旧プロセスの仮想アドレス空間（`mm_struct`）を破棄して新しい `mm_struct` を割り当て、`O_CLOEXEC` フラグ付きファイルディスクリプタをクローズし、シグナルハンドラを既定へ戻す。これ以降のエラーでは呼び出し元へ戻れず、カーネルはプロセスを `SIGSEGV` / `SIGKILL` で終了させる。
* **`setup_new_exec(bprm)`** および **`setup_arg_pages()`**: ユーザスタック領域の VMA を配置し、ASLR 有効時はスタック基底アドレスをランダム化する。

#### 4. `PT_LOAD` セグメントのマッピング（`elf_map`）
カーネルは本体 ELF のすべての `PT_LOAD` エントリを仮想アドレス空間へ `vm_mmap()` で展開する。
* **ロードベース（`load_bias`）の決定**:
  * **非 PIE（`ET_EXEC`）**: `load_bias = 0`。各セグメントは `p_vaddr` の固定アドレスへ配置される。
  * **PIE（`ET_DYN`）**: ASLR によりランダム化された `load_bias` を決定し、全 `PT_LOAD` の相対位置関係を保ったまま `p_vaddr + load_bias` へ配置する。
* **ページ保護属性**: `p_flags` の `PF_R` / `PF_W` / `PF_X` をそれぞれ `PROT_READ` / `PROT_WRITE` / `PROT_EXEC` に対応づける。ファイルオフセット `p_offset` と仮想アドレス `p_vaddr` は `p_offset % PAGE_SIZE == p_vaddr % PAGE_SIZE` を満たす必要がある。
* **`.bss` 領域のゼロ初期化**: `p_memsz > p_filesz` のセグメントでは、ファイル末尾を含む最終ページの端数を `padzero()`（`clear_user`）でゼロクリアし、超過ページ分を匿名ゼロマッピングで補完する。全 `PT_LOAD` の最高仮想アドレス直後がヒープ領域の初期境界（`mm->start_brk` / `mm->brk`）として設定される。
* **動的リンカのマッピング**: `PT_INTERP` が存在する場合、`load_elf_interp()` により `ld.so` の全 `PT_LOAD` セグメントも別個のランダム化された領域（`interp_load_addr`）へマップする。

#### 5. 初期ユーザスタックと Auxiliary Vector（`auxv`）の構築（`create_elf_tables`）
カーネルはユーザ空間遷移直前のスタック（`rsp` が指す位置）を System V AMD64 ABI 規定のレイアウトで構築する。

```text
低アドレス（スタックトップ）
  rsp ──▶ [ argc ]                      (8 bytes: 引数の個数)
          [ argv[0] ]                   (8 bytes: ポインタ → 文字列領域)
          [ argv[1] ]                   ...
          [ NULL ]                      (8 bytes: argv 終端)
          [ envp[0] ]                   (8 bytes: ポインタ → 環境変数領域)
          [ envp[1] ]                   ...
          [ NULL ]                      (8 bytes: envp 終端)
          [ auxv[0]: { a_type, a_val } ] (16 bytes: Elf64_auxv_t)
          [ auxv[1]: { a_type, a_val } ] ...
          [ { AT_NULL, 0 } ]            (16 bytes: auxv 終端)
          [ パディング / 16バイト整列 ]
          [ 16 bytes random data ]      (AT_RANDOM が指す暗号論的乱数)
          [ argv / envp 文字列本体 ]
          [ 実行ファイルパス文字列 ]      (AT_EXECFN が指す文字列)
高アドレス（スタックボトム）
```

カーネルが `auxv` に格納する主要エントリは以下の通りである。

| `a_type` | 格納される値 | 後段での用途 |
| :--- | :--- | :--- |
| **`AT_PHDR`** | 本体 Program Header Table の実行時仮想アドレス | `ld.so` が `l_addr = AT_PHDR - PT_PHDR.p_vaddr` で本体ベースアドレスを算出 |
| **`AT_PHENT`** | `sizeof(Elf64_Phdr)`（56） | Program Header 1 エントリのサイズ |
| **`AT_PHNUM`** | `ehdr->e_phnum` | Program Header の総数 |
| **`AT_PAGESZ`** | ページサイズ（4096） | `ld.so`・`libc` のメモリ整列・`mprotect` 計算 |
| **`AT_BASE`** | 動的リンカ（`ld.so`）のロードベースアドレス（静的バイナリでは `0`） | `ld.so` 自身のベース把握 |
| **`AT_ENTRY`** | 本体バイナリの実行時エントリポイント（`ehdr->e_entry + load_bias`） | `ld.so` が初期化完了後にジャンプする遷移先（`woody` では `stub_start`） |
| **`AT_RANDOM`** | スタック上の 16 バイト暗号論的乱数へのポインタ | スタックカナリア（`%fs:0x28`）およびポインタガード（`%fs:0x30`）のシード |
| **`AT_SYSINFO_EHDR`** | カーネルが自動マップした vDSO（`linux-vdso.so.1`）の先頭アドレス | `clock_gettime` 等のユーザ空間高速システムコール解決 |
| **`AT_SECURE`** | setuid/setgid 実行等の特権昇格フラグ | `ld.so` が `LD_PRELOAD` / `LD_LIBRARY_PATH` を無視するかの判定 |

#### 6. ユーザ空間への遷移（`start_thread`）
`ELF_PLAT_INIT` により `rdx` を含む汎用レジスタ群がゼロクリアされ、`start_thread(regs, elf_entry, bprm->p)` が以下の初期状態を設定してユーザ空間へ復帰する（`iretq` / `sysretq`）。
* **動的リンクバイナリ**: `rip = interp_ehdr->e_entry + interp_load_addr`（`ld.so` の `_start`）。
* **静的リンクバイナリ**: `rip = ehdr->e_entry + load_bias`（本体の `e_entry`、すなわち `woody` の `stub_start`）。このとき `rdx == 0` である。
* **`rsp`**: 初期スタックトップ（`argc` のアドレス、System V ABI 上 16 バイト整列）。

---

### 2.3 Phase 2: 動的リンカ（`ld-linux-x86-64.so.2`）による動的リンクと初期化

動的リンクバイナリでは、カーネルから制御を受け取った `ld.so` が本体の `e_entry` へ遷移する**前**に以下の全工程を完遂する（glibc `sysdeps/x86_64/dl-machine.h` および `elf/rtld.c`）。

#### 1. ブートストラップ自己再配置（`_start` → `_dl_start`）
`ld.so` のエントリポイント `_start`（`RTLD_START` マクロ）は現在の `rsp` を第 1 引数 `rdi` に渡して `_dl_start(void *arg)` を呼び出す。この段階では `ld.so` 自身の GOT・データ再配置すら未完了であるため、`_dl_start` は外部シンボルや静的グローバル変数を参照せず、自身の `_DYNAMIC` を RIP 相対で取得して自己再配置（`ELF_DYNAMIC_RELOCATE`）を完了させてから `_dl_start_final()` → `_dl_sysdep_start()` → `dl_main()` へ進む。

#### 2. `auxv` 解析と本体ロードベース `l_addr` の算出（`dl_main`）
`dl_main()` はスタック上の `auxv` を走査し、`AT_PHDR`・`AT_PHNUM`・`AT_ENTRY`・`AT_BASE`・`AT_RANDOM` 等を取得する。続いて本体バイナリを表す `struct link_map`（`main_map`）を生成し、`AT_PHDR` が指す Program Header Table を走査して `PT_PHDR` エントリから本体の実行時ロードベースを次式で算出する。

```text
l_addr = AT_PHDR - PT_PHDR.p_vaddr
```

この `l_addr` は以降のあらゆる動的セクション参照（`PT_DYNAMIC`、`.rela.*`、`.got`、`PT_GNU_RELRO` 等）の基底アドレスとして用いられる。

#### 3. `PT_DYNAMIC` 解析と依存共有ライブラリのロード
* `main_map` の `PT_DYNAMIC` セグメント（`.dynamic`）を解析し、動的文字列テーブル（`DT_STRTAB`）、動的シンボルテーブル（`DT_SYMTAB`）、ハッシュテーブル（`DT_GNU_HASH`）、再配置テーブル（`DT_RELA` / `DT_JMPREL`）、依存ライブラリ名（`DT_NEEDED`）等の所在を特定する。
* カーネルがマップ済みの vDSO（`AT_SYSINFO_EHDR`）をリンクマップへ登録する。
* `LD_PRELOAD`（`AT_SECURE == 0` 時）および各 `DT_NEEDED` エントリ（`libc.so.6` 等）を、規定の探索順（`DT_RPATH` → `LD_LIBRARY_PATH` → `DT_RUNPATH` → `/etc/ld.so.cache` → `/lib`・`/usr/lib`）で再帰的に探索・`open`・`mmap` する（`_dl_map_object_deps`）。
* 依存関係の有向グラフからグローバルシンボル探索順序（検索スコープ）とトポロジカルソートされた初期化順序配列（`l_initfini`）を構築する。

#### 4. シンボル解決と再配置（`_dl_relocate_object`）
ロード済みの全オブジェクト（依存ライブラリ群および本体バイナリ）に対して再配置を実行する。
* **データ・GOT 再配置**:
  * `R_X86_64_RELATIVE`: 自身のベースアドレス `l_addr + addend` を書き込む（PIE の内部ポインタ修正）。
  * `R_X86_64_GLOB_DAT` / `R_X86_64_64` / `R_X86_64_COPY`: 外部共有ライブラリのグローバル変数や関数アドレスをシンボルテーブルから検索し、GOT やデータ領域へ書き込む。
* **関数呼び出し（PLT / GOT）の再配置（`R_X86_64_JUMP_SLOT`）**:
  * **Lazy Binding（遅延解決）**: 既定で関数呼び出しスロットに `.plt` のリゾルバスタブを指させ、初回呼び出し時に `_dl_runtime_resolve` が実アドレスへ書き換える。
  * **Eager Binding / Full RELRO（`DT_BIND_NOW` / `DF_1_NOW` / `LD_BIND_NOW=1`）**: 現代の Ubuntu / Debian 系 GCC 既定（`-Wl,-z,relro,-z,now`）では、`e_entry` 到達前のこの段階で全 `JUMP_SLOT` を即時解決する。
* **GNU IFUNC リゾルバの実行（`R_X86_64_IRELATIVE`）**:
  CPU 機能（AVX2/SSE4.2 等）に応じて最適実装を選択する Indirect Function（IFUNC）の再配置では、**`ld.so` が再配置処理の途中でリゾルバ関数を直接呼び出し**、その戻り値（関数ポインタ）を GOT へ書き込む。本体バイナリに `R_X86_64_IRELATIVE` が含まれる場合、`e_entry` より前に本体の `.text` コードが実行される要因となる。

#### 5. 初期スレッド TLS・TCB・セキュリティガードの確立
`ld.so` は本体および全共有ライブラリの `PT_TLS` セグメント情報を集計し、初期スレッド（メインスレッド）用の静的 TLS ブロックと TCB（Thread Control Block: `struct pthread`）および DTV（Dynamic Thread Vector）を割り当てる。
* 各モジュールの `.tdata`（ファイル実体）をコピーし、`.tbss` をゼロ初期化する。
* `arch_prctl(ARCH_SET_FS, tcb_addr)` システムコールにより `%fs` ベースレジスタを設定する。
* `AT_RANDOM` の 16 バイト乱数から、スタックバッファオーバーフロー検知用カナリア（`%fs:0x28`、先頭 1 バイトは文字列関数による漏洩防止のため通常 `0x00`）と内部関数ポインタ暗号化用のポインタガード（`%fs:0x30`）を書き込む。

#### 6. `PT_GNU_RELRO` の読取専用化（`_dl_protect_relro`）
再配置が完了したオブジェクトのうち `PT_GNU_RELRO` を持つものについて、その範囲（通常 `.init_array`, `.fini_array`, `.dynamic`, `.got` 等）に対し `mprotect(addr, len, PROT_READ)` を発行し、書き込み権限を剥奪する。これにより、以後の実行中に GOT 書き換え攻撃（GOT overwrite）を防ぐ構造となる。

#### 7. 初期化関数群の実行（`_dl_init`）
`_dl_start` が本体の `user_entry`（`AT_ENTRY`）を `rax` に返して `_dl_start_user` へ戻ると、`_dl_start_user` は `user_entry` を `r12` へ退避したうえで `_dl_init(main_map, argc, argv, envp)` を呼び出す。
1. **本体の `DT_PREINIT_ARRAY`**: 存在する場合のみ（AddressSanitizer 等の特殊ランタイム）最優先で実行される。これも `e_entry` より前に本体コードが走る例外経路である。
2. **依存共有ライブラリ群の初期化**: `l_initfini` を依存関係の末端から逆順に走査し、各共有ライブラリ（`libc.so.6`, `libstdc++.so.6` 等）の `DT_INIT`（`.init`）および `DT_INIT_ARRAY`（`.init_array`）を実行する。
3. **本体の `DT_INIT` / `DT_INIT_ARRAY` のスキップ**: `_dl_init` のループは `i = l_initfini_len - 1` から `i >= 1` までで終了し、インデックス `0`（本体バイナリ `main_map`）は実行しない。本体の初期化関数群は Phase 4 の `__libc_start_main` へ委譲される。

#### 8. `e_entry` への制御移譲（`_dl_start_user` 末尾）
`_dl_init` の復帰後、`_dl_start_user` は以下の状態で本体エントリポイント（`r12 = AT_ENTRY`）へジャンプする（`jmp *%r12`）。
* **`rdx`**: `&_dl_fini`（プロセス終了時に共有ライブラリのデストラクタを実行する終了ハンドラ。System V AMD64 ABI 3.4.1 に規定）。
* **`rsp`**: カーネルが構築した初期スタックのトップ（`argc` を指すアドレス）。

---

### 2.4 Phase 3: `woody` 復号スタブ（`e_entry = stub_start` → `OEP`）

パック済みバイナリ `./woody` では `Elf64_Ehdr.e_entry` が注入セグメント先頭の `stub_start` へ書き換えられているため、Phase 2 の `jmp *%r12`（静的バイナリでは Phase 1 の `start_thread`）は元バイナリの `_start` ではなく `woody` の復号スタブへ到達する。詳細は [assembly_stub.md](./assembly_stub.md) を参照。

ライフサイクル上の要点は以下の 4 点に集約される。
1. **ASLR / PIE ロードバイアスの実行時復元**: RIP 相対で自身の実行時アドレス（`lea r12, [rel stub_start]`）と隣接 `t_payload`（`lea r15, [rel stub_start + STUB_SIZE]`）を取得し、`base_addr = runtime_stub_start - t_payload.stub_vaddr` を算出する（非 PIE では `0`、PIE では `l_addr` と一致）。
2. **インプレース RC4 復号**: `[executable_segment_addr + base_addr, +executable_segment_size)` の暗号化済み実行セグメントを RC4（`init_state` → `ksa` → `rc4`）で元の機械語へ復元する。パック時に `src/parser.c` が対象 `PT_LOAD` へ `PF_W` を付与済みであり、かつ `has_forbidden_overlap()` により `PT_GNU_RELRO` との重複を排除しているため、書き込み権限違反（`SIGSEGV`）は発生しない。
3. **libc 非依存のバナー出力**: Phase 3 の時点ではプロセス側の C ランタイム初期化が未了であり、かつ元バイナリの GOT/PLT に依存できないため、レジスタ退避（`PUSH_VOLATILE_REG` / `POP_VOLATILE_REG`）のうえで `syscall` 命令により直接 `write(1, "....WOODY....\n", 14)` を発行する。
4. **ABI 不変条件の維持と OEP 遷移**: `rdx`（`_dl_fini` または静的バイナリの `0`）および `rsp`（`argc` を指す初期スタックトップ）を一切変化させずに、`jmp (original_entry_point + base_addr)` で元バイナリの本来のエントリポイント（`_start`）へ制御を引き渡す。

---

### 2.5 Phase 4: C ランタイム起動から `int main()` 突入まで（`_start` → `__libc_start_main` → `main`）

復号完了後に制御を受け取った元バイナリの `_start` から `int main()` までの工程は、C ランタイムオブジェクト（`crt1.o` / PIE では `Scrt1.o`）と glibc の `__libc_start_main` によって担われる。

#### 1. `_start`（`crt1.o` / `Scrt1.o`, glibc `sysdeps/x86_64/start.S`）
現代の x86-64 Linux（glibc 2.34 以降、例: Ubuntu 環境の PIE バイナリ `resources/sample`）における `_start` の実機械語シーケンスは以下の通りである。

```asm
<_start>:
    endbr64                              ; Intel CET (IBT) 間接分岐ランディングパッド
    xor    ebp, ebp                      ; ABI 規定のスタックフレーム終端マーカー (%rbp = 0)
    mov    r9, rdx                       ; 第 6 引数: rtld_fini (= _dl_fini または 0)
    pop    rsi                           ; 第 2 引数: argc（スタックから取り出し、rsp は argv へ進む）
    mov    rdx, rsp                      ; 第 3 引数: argv (= &argv[0])
    and    rsp, 0xfffffffffffffff0       ; System V ABI の 16 バイトスタック整列を保証
    push   rax                           ; ダミー 8 バイト積込（次行と合わせ 16 バイト整列を維持）
    push   rsp                           ; 第 7 引数 (スタック渡し): stack_end
    xor    r8d, r8d                      ; 第 5 引数: fini = NULL (glibc 2.34 以降)
    xor    ecx, ecx                      ; 第 4 引数: init = NULL (glibc 2.34 以降)
    lea    rdi, [rip + <main>]           ; 第 1 引数: main 関数アドレス (PIE では RIP 相対)
    call   QWORD PTR [rip + <__libc_start_main@GOTPCREL>]
    hlt                                  ; __libc_start_main は戻らない（万一戻った場合のトラップ）
```

> [!NOTE]
> **glibc 2.34 における ABI 変更**: glibc 2.33 以前は `_start` が第 4 引数 `rcx` に `__libc_csu_init`、第 5 引数 `r8` に `__libc_csu_fini`（バイナリに静的にリンクされた関数）を渡していた。glibc 2.34 以降（`__libc_start_main@GLIBC_2.34`）ではこれらが廃止され、`init = NULL`, `fini = NULL` を渡す代わりに `__libc_start_main` 自身が本体の `DT_INIT` / `DT_INIT_ARRAY`（および `DT_FINI_ARRAY` / `DT_FINI`）を直接参照・実行する構造へ移行した。

#### 2. `__libc_start_main`（glibc `csu/libc-start.c: __libc_start_main_impl`）
`__libc_start_main` のシグネチャは概ね次の通りである。

```c
int __libc_start_main(
    int (*main)(int, char **, char **),  /* rdi */
    int argc,                            /* rsi */
    char **argv,                         /* rdx */
    int (*init)(int, char **, char **),  /* rcx (glibc 2.34+ では NULL) */
    void (*fini)(void),                  /* r8  (glibc 2.34+ では NULL) */
    void (*rtld_fini)(void),             /* r9  (_dl_fini または 0) */
    void *stack_end                      /* stack */
);
```

内部では以下の処理が順次実行される。

1. **`envp`・`auxv` の特定と基本グローバル変数の設定**:
   * `char **ev = &argv[argc + 1]` として環境変数配列の先頭を求め、グローバル変数 `__environ`（`environ`）へ設定する。
   * 動的リンク時は `ld.so` が既に設定済みの情報と整合させ、静的リンク時は `ev` 終端直後の `auxv` を走査して `AT_PAGESZ`・`AT_RANDOM`・`AT_SYSINFO_EHDR`・`AT_PHDR` 等を自ら回収する。
   * `__libc_stack_end`、`__progname`（`argv[0]` のベース名）等を確立する。
2. **（静的リンクバイナリのみ）`ld.so` 相当の基盤初期化**:
   動的リンカを経由しない静的リンクバイナリでは、この段階で `libc` 自身が `R_X86_64_IRELATIVE`（IFUNC）の解決、静的 TLS と `%fs`（`ARCH_SET_FS`）の初期化、スタックカナリア・ポインタガード設定、および `PT_GNU_RELRO` の保護適用を実行する。
3. **プロセス実行環境・終了ハンドラの登録**:
   * `rtld_fini`（`_dl_fini`）が非 NULL であれば `__cxa_atexit` へ登録し、正常終了時に共有ライブラリのデストラクタが確実に呼ばれるようにする。
   * `libc` 内部のスレッド／ロック基盤・終了処理基盤を整える（`stdio` や `malloc` アリーナの一部は初回使用時に遅延初期化される）。
4. **本体バイナリのコンストラクタ実行（`call_init`）**:
   * `init != NULL`（glibc 2.33 以前の旧バイナリ）であれば `init(argc, argv, ev)`（`__libc_csu_init`）を呼び出す。
   * `init == NULL`（glibc 2.34 以降）であれば、`main_map` の動的情報から本体の `DT_INIT`（`.init` セクションの `_init`）および `DT_INIT_ARRAY`（`.init_array` セクション内の全関数ポインタ）を登録順に実行する（静的バイナリではリンカ生成シンボル `__init_array_start`〜`__init_array_end` を走査）。
   * ここで C の `__attribute__((constructor))` 関数や C++ のグローバル／静的オブジェクトのコンストラクタがすべて実行される。
5. **`int main()` の呼び出し（`__libc_start_call_main`）**:
   * メインスレッドが `pthread_exit(3)` を呼んだ場合にも安全に巻き戻せるよう、アンワインド用バッファ（`struct __pthread_unwind_buf` / `setjmp` 相当）をスタック上に設定し、TCB へ登録する。
   * ついにユーザコードである **`int result = main(argc, argv, __environ)`** を呼び出す。

#### 3. 参考: `main()` 復帰後の終了シーケンス
`main()` が戻り値 `result` を返すと、`__libc_start_call_main` は直ちに `exit(result)` を呼び出す。`exit()` は以下を逆順で実行し、`exit_group(2)` システムコールでプロセス内の全スレッドを終了させる。
1. `atexit(3)` / `__cxa_atexit` 登録済みハンドラ（C++ ローカル静的変数のデストラクタ等）の実行。
2. 登録済みの `rtld_fini`（`_dl_fini`）による本体および全共有ライブラリの `DT_FINI_ARRAY`（`__attribute__((destructor))`・C++ グローバルデストラクタ）と `DT_FINI`（`.fini`）の逆順実行。
3. オープン済み `stdio` ストリーム（`stdout` 等）のフラッシュ・クローズ。
4. `_exit(result)` → `exit_group(result)` システムコール。

---

## 3. 共有ライブラリの解決と `libc` 初期化の正確な分界

「動的ライブラリの解決は `e_entry` の前だが、`libc` の初期化は後か」という問いに対しては、`libc` の初期化を **2 層（共有ライブラリ層とプロセス実行環境層）** に分離して理解する必要がある。

1. **`e_entry` より前（Phase 2: `ld.so`）で完了する処理**:
   * **共有ライブラリの探索・`mmap` 展開**（`libc.so.6` を含む全 `DT_NEEDED`）。
   * **シンボル解決と GOT 再配置**（現代の Ubuntu 既定である Full RELRO / `BIND_NOW` では、`printf` 等の関数アドレス解決もすべてここで完了する。Lazy binding 環境では初回呼出時に `_dl_runtime_resolve` が解決する）。
   * **TLS（`%fs`）およびスタックカナリアの初期設定**と **`PT_GNU_RELRO` の読取専用化**。
   * **共有ライブラリ自身（`libc.so.6` 等）の ELF ライブラリ初期化**（`_dl_init` による共有ライブラリ側の `DT_INIT` / `DT_INIT_ARRAY`）。
2. **`e_entry` より後（Phase 4: `_start` → `__libc_start_main`）で行われる処理**:
   * **プロセス固有の C ランタイム初期化**（`argc`/`argv`/`envp` の取り込み、`__environ`・`__progname`・終了ハンドラ `rtld_fini` の登録、プロセス起動に伴う `libc` 実行環境の最終確立）。
   * **本体バイナリ側のコンストラクタ実行**（`DT_INIT`（`.init`）および `DT_INIT_ARRAY`（`__attribute__((constructor))` や C++ 静的オブジェクトのコンストラクタ））。
   * **`main()` の呼び出しおよび `exit()` 終了処理**。

この分界があるため、本体バイナリの `.init` や `__attribute__((constructor))` を含む実行コード（`.text` 等）は `e_entry` より前には実行されず、`woody` の復号スタブ（Phase 3）による復号後に `__libc_start_main` から正常に実行される。

> [!NOTE]
> 静的リンクバイナリ（`PT_INTERP` を持たない ELF）では Phase 2 が存在しないため、カーネル（Phase 1）から直接 `AT_ENTRY`（`stub_start`）へ制御が渡り、復号後に OEP の `_start` が静的リンク版 `__libc_start_main` を呼び出して IFUNC・TLS・RELRO・コンストラクタ初期化を行う。

---

## 4. パッカーの暗号化対象と `e_entry` 前参照物の衝突マトリクス

Phase 1・Phase 2 でカーネルまたは `ld.so` がアクセス・実行・権限変更する領域が暗号化対象（現行の `woody_woodpacker` では OEP を含む実行可能 `PT_LOAD` セグメントのファイル実体 `[p_offset, p_offset + p_filesz)` / `[p_vaddr, p_vaddr + p_filesz)`）に含まれていると、`stub_start` へ到達する前に破綻するか、復号書き込み時に `SIGSEGV` する。

| ELF 要素 | アクセス主体とタイミング | 暗号化対象に含めた場合の障害機序 | 現行パッカー（[src/parser.c](../src/parser.c)）での扱い |
| :--- | :--- | :--- | :--- |
| **`Elf64_Ehdr`** | Phase 1（カーネル） | マジック・ヘッダ破損により `execve` 失敗 | `has_forbidden_overlap` で拒否（`enc_off_start < sizeof(Elf64_Ehdr)`） |
| **Program Header Table** | Phase 1（カーネル）・Phase 2（`ld.so`） | セグメント配置や `AT_PHDR` 解釈が破綻。また `inject.c` が暗号化済み Phdr を複製してしまう | `has_forbidden_overlap` で拒否（ファイルオフセット重複検査） |
| **`PT_INTERP`** | Phase 1（カーネル） | 動的リンカパスが文字化けし `ENOENT` で起動不能 | `has_forbidden_overlap` で拒否（ファイル・仮想アドレス双方を検査） |
| **`PT_DYNAMIC`** (`.dynamic`) | Phase 2（`ld.so`） | `DT_NEEDED` / `.dynsym` / `.rela.*` のポインタが破壊され `ld.so` が **SIGSEGV** | `has_forbidden_overlap` で拒否（ファイル・仮想アドレス双方を検査） |
| **`PT_GNU_RELRO`** | Phase 2（`ld.so`） | `e_entry` 到達前に `mprotect(PROT_READ)` で `PF_W` が剥奪され、スタブのインプレース復号書込で **SIGSEGV** | `has_forbidden_overlap` で拒否（ファイル・仮想アドレス双方を検査） |
| **`PT_TLS`** (`.tdata` / `.tbss`) | Phase 2（`ld.so`） | 暗号化バイト列が初期スレッドの TLS 変数初期値として展開され元挙動が破壊される | `has_forbidden_overlap` で拒否（ファイル・仮想アドレス双方を検査） |
| **動的メタデータ** (`.dynsym`, `.dynstr`, `.gnu.hash`, `.rela.*`) | Phase 2（`ld.so`） | 2 セグメント ELF（`-Wl,-z,noseparate-code`）では先頭 `PT_LOAD` に `.text` と同居する。暗号化すると `ld.so` が **SIGSEGV** | 先頭 `PT_LOAD` が `p_offset == 0` のため `Ehdr` / `PT_INTERP` 重複として間接拒否 |
| **IFUNC リゾルバ** (`R_X86_64_IRELATIVE`) | Phase 2（`ld.so`） | 再配置中に `ld.so` が本体 `.text` 内のリゾルバ関数を直接呼び出すため **SIGILL / SIGSEGV** | `e_entry` フック方式の構造的制約（静的未検査） |
| **`DT_PREINIT_ARRAY`** | Phase 2（`ld.so`） | `_dl_init` が `e_entry` 前に本体内関数を呼び出すため **SIGILL / SIGSEGV** | 通常バイナリでは稀（ASan 等）。構造的制約（静的未検査） |
| **`.init`, `.plt`, `.text`, `.fini`**（通常関数・`ctor`/`dtor`） | Phase 4（`e_entry` 後） | `stub_start` が復号してから実行されるため正常動作 | **安全に暗号化可能** |

---

## 5. `woody` の設計要件との対応

1. **`PT_PHDR` の再配置更新が必須である理由（[src/inject.c](../src/inject.c)）**:
   Phase 1 でカーネルが `e_phoff` を包含する `PT_LOAD` から `AT_PHDR` を算出し、Phase 2 で `ld.so` が `l_addr = AT_PHDR - PT_PHDR.p_vaddr` として PIE の ASLR ベースアドレスを求める。Program Header Table を新規 `PT_LOAD` 内へ移動した際、`PT_PHDR` の `p_offset` / `p_vaddr` / `p_paddr` / `p_filesz` / `p_memsz` を連動更新しなければ、Phase 2 の `l_addr` 算出が破綻し `ld.so` がクラッシュする。
2. **`has_forbidden_overlap` がファイルオフセットと仮想アドレスの両方を検査する理由（[src/parser.c](../src/parser.c)）**:
   Phase 1 のカーネルはファイルオフセット経由で `Elf64_Ehdr`・Phdr・`PT_INTERP` を参照し、Phase 2 の `ld.so` はマップ済み仮想アドレス空間上で `PT_DYNAMIC`・`PT_GNU_RELRO`・`PT_TLS` を操作する（特に `PT_GNU_RELRO` はページ境界に跨る仮想アドレス範囲へ `mprotect` を適用する）。したがって、暗号化対象セグメントとの重複検査はファイル区間 `[p_offset, p_offset + p_filesz)` と仮想アドレス区間 `[p_vaddr, p_vaddr + p_filesz)` の双方で行う必要がある。
3. **`stub.s` が `rdx` と `rsp` を保存する理由（[src/stub.s](../src/stub.s)）**:
   Phase 2 末尾で `ld.so`（`_dl_start_user`）が `rdx` に `_dl_fini` の関数ポインタを設定し、`rsp` が `argc`/`argv`/`envp`/`auxv` の先頭を指す状態で `stub_start` へ遷移する。Phase 4 の `_start`（`crt1.o` / `Scrt1.o`）は `mov r9, rdx`・`pop rsi`・`mov rdx, rsp` によってこの `rdx` と `rsp` をそのまま `__libc_start_main` へ引き渡すため、スタブは `rdx` と `rsp` を破壊せずに OEP へジャンプする必要がある。
4. **`stub.s` が `printf` ではなく `write(2)` システムコールを直接発行する理由**:
   Phase 3 の時点で `libc.so.6` 自体はメモリ上へマップ済みだが、プロセス側の C ランタイム（`__libc_start_main` によるプロセス環境確立等）が未完了であり、かつスタブは元バイナリの GOT/PLT へ依存せず独立した位置独立コード（PIC）として動作する必要があるため、`syscall` 命令で直接 `write(1, "....WOODY....\n", 14)` を発行する設計となっている。
