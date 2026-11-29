# 復号スタブ（`stub.s`・`rc4.s`）の設計と動作原理

`woody_woodpacker` が生成する自己復号バイナリ `woody` の先頭実行部（`src/stub.s` および `src/rc4.s`）のアーキテクチャ、メモリ配置、レジスタ設計、および RC4 復号ロジックの技術仕様をまとめる。

---

## 1. ビルド時の直接オブジェクトリンク方式（`nasm -f elf64`）

本プロジェクトでは、アセンブリ製スタブを実行時に外部ファイルとして読み込まず、また `xxd` 等の中間ツールにも依存せず、`nasm -f elf64` で生成したオブジェクトファイルをパッカー本体へ直接リンクする方式を採る（`Makefile` 33–34, 64–65 行目）。

```text
src/stub.s (+ %include src/rc4.s)
   │  nasm -f elf64
   ▼
obj/stub.o            (global シンボル stub_start / stub_end を公開する ELF64 オブジェクト)
   │  cc で通常リンク
   ▼
src/inject.c          (extern unsigned char stub_start[] / stub_end[] で先頭とサイズを直接参照)
```

- **利点**: パッカー実行ファイル（`woody_woodpacker`）が単体で完結し、実行時の外部ファイル探索にもビルド時の `xxd` にも依存しない。
- **シンボル衝突と警告対策**:
  - C ランタイム（`crt1.o`）の `_start` との衝突を避けるため、公開シンボル名を `stub_start` / `stub_end` とする。
  - `src/stub.s` 末尾に `section .note.GNU-stack noalloc noexec nowrite progbits` を記述し、GNU リンカの実行可能スタック警告を抑止する。

---

## 2. 注入後のバイナリレイアウトと `t_payload` 契約

`src/inject.c` は元 ELF の末尾をページ境界（`0x1000`）へ整列した位置 `stub_poffset` から、以下の順にデータを連続配置し、全体を 1 つの新規 `PT_LOAD` セグメント（`PF_R | PF_W | PF_X`）として登録する。

```text
+-----------------------+------------------+-----------------------------+-------------------+-------------------+
| 元 ELF バイナリ        | 0x1000 整列パディング | stub (stub_start..stub_end) | t_payload (48 B)  | 新 Phdr テーブル   |
+-----------------------+------------------+-----------------------------+-------------------+-------------------+
^                                          ^                             ^
0                                     stub_poffset                 stub_start + STUB_SIZE
                                     (stub_vaddr)                  (r15 が指す位置)
```

`stub.s` は末尾ラベル `stub_end` により自身のサイズ `STUB_SIZE = stub_end - stub_start` をアセンブル時定数として計算し、`lea r15, [rel stub_start + STUB_SIZE]` で直後に隣接する `t_payload` の実行時アドレスを取得する。C 側（`src/inject.c`）では `get_stub_size()` が `(size_t)(stub_end - stub_start)` を返す。

### `t_payload` オフセット対応表（`include/woody.h` ↔ `src/stub.s`）

| オフセット | サイズ | `woody.h` フィールド | `stub.s` 定数 | 内容 |
| :--- | :--- | :--- | :--- | :--- |
| `+0` | 8 B | `executable_segment_addr` | `executable_addr` | 暗号化対象 `PT_LOAD` の仮想アドレス `p_vaddr` |
| `+8` | 8 B | `executable_segment_size` | `executable_size` | 暗号化対象のファイルバイト長 `p_filesz` |
| `+16` | 8 B | `original_entry_point` | `original_entry_point` | 元バイナリの `e_entry`（OEP） |
| `+24` | 8 B | `stub_vaddr` | `stub_vaddr` | スタブの静的仮想アドレス |
| `+32` | 16 B | `key[16]` | `key_offset` | RC4 復号鍵（16 バイト） |

---

## 3. `src/stub.s` の処理フローとロジック

`stub.s` は `default rel`（RIP 相対アドレッシング既定）で記述された完全な位置独立コード（PIC）である。

### 3.1 ASLR / PIE 対応のベースアドレス算出（`stub_start`）

```nasm
lea  r12, [rel stub_start]              ; 実行時にメモリへ配置された stub_start の実アドレス
lea  r15, [rel stub_start + STUB_SIZE]  ; 隣接する t_payload の実アドレス
mov  rax, [r15 + stub_vaddr]            ; 注入時に割り当てた静的仮想アドレス
sub  r12, rax                           ; base_addr = 実行時実アドレス - 静的仮想アドレス
```

- **PIE（`ET_DYN`）の場合**: ASLR により決定されたランダムなロードベースアドレスが `r12` に求まる。
- **非 PIE（`ET_EXEC`）の場合**: 実行時アドレスと `stub_vaddr` が一致するため `r12 == 0` となる。
- この減算により、以降すべてのアドレス解決（`暗号化領域 = executable_addr + r12`、`OEP = original_entry_point + r12`）が PIE・非 PIE 共通の単一式で動作する。

### 3.2 `stub.s` における callee-saved レジスタの役割分担

| レジスタ | 保持する値 |
| :--- | :--- |
| `r12` | ロードベースアドレス `base_addr` |
| `r13` | 復号対象サイズ `executable_size` |
| `r14` | 復号対象の実行時先頭アドレス（`executable_addr + r12`） |
| `r15` | `t_payload` の実行時先頭アドレス |

### 3.3 制御フロー（`stub_start` → `decrypt` → `goto_OEP`）

1. **関数群の飛び越し**: 注入後の `e_entry` は `stub_start`（`stub_vaddr`）を指すため、`stub_start` で `r12`–`r15` を初期化した直後に `jmp decrypt` で `%include "./src/rc4.s"` の関数定義領域を飛び越える。
2. **RC4 インプレース復号（`decrypt`）**:
   - `init_state(&STATE, 256)` で S-box 配列（スタブ末尾の 256 バイト領域 `STATE`）を初期化する。
   - `ksa(r15 + key_offset, &STATE, 16)` で 16 バイト鍵を用いて S-box を攪拌する。
   - `rc4(&STATE, r14, r13)` で暗号化済みコードセグメントをメモリ上でインプレース復号する。
   - ※ 復号対象セグメントには `parser.c` で `PF_W` が付与済みであり、`STATE` を含むスタブセグメント自体も `PF_R | PF_W | PF_X` のため双方への書き込みが成立する。
3. **バナー出力と OEP への遷移（`goto_OEP`）**:
   - libc に依存せず Linux x86-64 システムコール `write(2)`（`rax = 1`, `rdi = 1`, `rsi = &GREETING`, `rdx = 14`）を `syscall` 命令で直接発行し、`....WOODY....\n` を標準出力へ書き出す。
   - `rax = [r15 + original_entry_point] + r12` を算出し、`jmp rax` で元プログラムのエントリポイント（OEP）へ制御を移す。

---

## 4. `src/rc4.s` の構成と ABI・アルゴリズム詳細

`rc4.s` は System V AMD64 ABI（引数: `rdi`, `rsi`, `rdx`、返り値: `rax`）に準拠した独立サブルーチン群とレジスタ退避マクロを提供する。

### 4.1 マクロによるレジスタ保護とスタック整列

- **`PROLOGUE` / `EPILOGUE`**: `rbp` の退避・復元による標準スタックフレーム形成。
- **`PUSH_CALLEE_SAVED` / `POP_CALLEE_SAVED`**: `rbx`, `r12`, `r13`, `r14`, `r15` の 5 本（40 バイト）を退避し、`sub rsp, 8` で 48 バイト（16 の倍数）へ整列する。これにより、`stub.s` が保持する `r12`–`r15` がサブルーチン呼び出しで破壊されない。
- **`PUSH_VOLATILE_REG` / `POP_VOLATILE_REG`**: 呼び出し元保存レジスタ 9 本（`rax`, `rcx`, `rdx`, `rsi`, `rdi`, `r8`–`r11`）を退避・復元する。特に、Linux カーネル／動的リンカが `_start` 開始時に `rdx` へ格納して渡す終了ハンドラ（`rtld_fini`）を破壊せずに OEP（glibc の `_start`）へ引き継ぐ上で不可欠である。

### 4.2 サブルーチン一覧

| 関数 | シグネチャ（相当） | ロジック |
| :--- | :--- | :--- |
| `swap` | `void swap(uint8_t *rdi, uint8_t *rsi)` | `[rdi]` と `[rsi]` の 1 バイトを `al` / `cl` 経由で交換する。 |
| `init_state` | `void init_state(uint8_t *rdi, size_t rsi)` | `rcx = 0` から `rsi - 1` まで `rdi[rcx] = (uint8_t)rcx` を書き込む（恒等置換の生成）。 |
| `modulo` | `size_t modulo(size_t rdi, size_t rsi)` | `xor rdx, rdx; mov rax, rdi; div rsi` により 128-bit 符号なし除算 `rdx:rax / rsi` を実行し、余り `rdx` を `rax` で返す。 |
| `ksa` | `void ksa(char *key, uint8_t *state, size_t len)` | Key-Scheduling Algorithm。`i = 0..255` について `j = (j + state[i] + key[i % len]) % 256` を算出し、`swap(&state[i], &state[j])` を反復する。 |
| `rc4` | `void rc4(uint8_t *state, char *str, size_t len)` | Pseudo-Random Generation Algorithm（PRGA）。`n = 0..len-1` について `i = (i + 1) % 256`, `j = (j + state[i]) % 256`, `swap(&state[i], &state[j])`, `seed = state[(state[i] + state[j]) % 256]` を求め、`xor byte [r9 + r13], r14b` で対象メモリをインプレース復号する。 |

RC4 は擬似乱数鍵ストリームと平文／暗号文の排他的論理和（XOR）を取る対称ストリーム暗号であるため、`src/rc4.c`（パック時の暗号化）と `src/rc4.s`（実行時の復号）は同一の `init_state` → `ksa` → `rc4` アルゴリズムを実行することで元の機械語を完全に復元する。
