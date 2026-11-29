# Binutils・ELF64 バイナリ解析リファレンス

`woody_woodpacker` のような ELF64 バイナリ操作・パッカーの実装・デバッグ・検証に用いる GNU `binutils` および周辺ツールの主要オプション一覧である。

---

## 1. `readelf` — ELF ヘッダ・セグメント・セクションの解析

`readelf` は GNU BFD ライブラリを介さず ELF 構造体を直接解析する。セクションヘッダが削除（strip）または改変されたバイナリに対しても正確に動作する。

| オプション | 機能 | `woody_woodpacker` での主な用途 |
| :--- | :--- | :--- |
| `-h` | ELF ヘッダ（`Elf64_Ehdr`）を表示 | `e_type`（`EXEC`/`DYN`）、`e_entry`（`stub_vaddr`）、`e_phoff`、`e_phnum`、`e_phentsize` の確認 |
| `-l` | Program Header（`Elf64_Phdr`）とセグメント対応を表示 | 実行セグメントへの `PF_W` 付与、新規 `RWE` スタブ用 `PT_LOAD` の追加、再配置された `PT_PHDR` の確認 |
| `-S` | Section Header（`Elf64_Shdr`）を表示 | `.text`、`.rodata`、`.data`、`.bss` のオフセット・仮想アドレス確認 |
| `-s` | シンボルテーブル（`.symtab` / `.dynsym`）を表示 | `_start`、`main`、外部シンボルの位置確認 |
| `-d` | 動的セクション（`.dynamic`）を表示 | `DT_NEEDED`、PIE フラグ（`FLAGS_1`）、再配置テーブルの確認 |
| `-W` | 出力幅の折り返し・切り詰めを抑止 | `-l` や `-S` と併用する（例: `readelf -Wl woody`） |
| `-a` | 全ヘッダ・テーブルを一括表示 | `-h -l -S -s -r -d -V -A -I` の一括出力 |

使用例:
```bash
readelf -h -Wl resources/sample
readelf -h -Wl woody
```

---

## 2. `objdump` — 逆アセンブルおよびセクション生ダンプ

`objdump` は GNU BFD を介して機械語の逆アセンブルやセクション内容のダンプを行う。セクション単位の解析は `Elf64_Shdr` に依存するため、既存セクション外へ追記したスタブを調べる場合は `-b binary` による生バイナリ逆アセンブルまたは `xxd` / `hexdump` を用いる。

| オプション | 機能 |
| :--- | :--- |
| `-d` | 実行可能セクション（`.text`, `.plt` 等）を逆アセンブル |
| `-D` | データセクションを含む全セクションを逆アセンブル |
| `-M intel` | Intel 記法で表示（既定は AT&T 記法） |
| `-j <name>` | 対象セクションを限定（例: `-j .text`） |
| `-s` | セクション内容を 16 進数 + ASCII でダンプ |
| `-f` | ファイルヘッダ概要（アーキテクチャ・フラグ・開始アドレス）を表示 |
| `-p` | フォーマット固有情報（Program Header・動的セクション）を表示 |
| `-b binary -m i386:x86-64` | ELF ヘッダを持たない生の x86-64 機械語ファイルとして解釈 |

使用例:
```bash
# .text を Intel 記法で逆アセンブル（暗号化前後の比較）
objdump -d -M intel -j .text resources/sample
objdump -d -M intel -j .text woody

# スタブ用オブジェクトファイル（obj/stub.o）を逆アセンブル
objdump -d -M intel obj/stub.o

# ELF ヘッダを持たない生の x86-64 機械語ファイル（例: nasm -f bin 出力）を逆アセンブル
objdump -D -b binary -m i386:x86-64 -M intel stub.bin
```

---

## 3. `nm` — シンボル一覧の取得

`nm` はオブジェクトファイルや実行ファイル内のシンボル名・アドレス・種別を一覧表示する。

| オプション | 機能 |
| :--- | :--- |
| *(なし)* | `.symtab` を表示（strip 済みバイナリでは `no symbols` となる） |
| `-D`, `--dynamic` | `.dynsym` を表示（strip 済みの動的リンクバイナリでも取得） |
| `-n`, `--numeric-sort` | 仮想アドレス昇順でソート |
| `-u`, `--undefined-only` | 未定義（外部参照）シンボルのみ表示 |
| `--defined-only` | 定義済みシンボルのみ表示 |
| `-C`, `--demangle` | C++ のマングル済みシンボル名を復元 |

主なシンボル種別記号（大文字 = グローバル/外部公開、小文字 = ローカル）:
- `T` / `t`: 実行コード（`.text`）
- `D` / `d`: 初期化済み書込可能データ（`.data`）
- `B` / `b`: 未初期化データ（`.bss`）
- `R` / `r`: 読取専用データ（`.rodata`）
- `U`: 未定義シンボル（リンカ・動的ローダにより解決）

使用例:
```bash
nm -n resources/sample
nm -D woody
```

---

## 4. 補助ツール

| コマンド・オプション | 用途 |
| :--- | :--- |
| `file <bin>` | ELF クラス（32/64-bit）、エンディアン、PIE / 非 PIE、動的/静的リンク、strip 有無の簡易判別 |
| `xxd -s <off> -l <len> <bin>` | 指定ファイルオフセットから任意バイト数を 16 進 + ASCII で表示（`stub_poffset` や `t_payload` の確認） |
| `hexdump -C -s <off> -n <len> <bin>` | 指定オフセットの標準 16 進 + ASCII ダンプ |
| `strip -s <bin>` | `.symtab` およびデバッグ情報を削除（strip 済みバイナリのテスト生成） |
| `strings <bin>` | バイナリ内の印字可能 ASCII 文字列を抽出（`....WOODY....` や暗号化状態の目視確認） |
| `ldd <bin>` | 動的ローダが解決する共有ライブラリ依存一覧を表示 |

---

## 5. Program Header と Section Header の読み方

ELF バイナリは **実行ビュー（Program Header / セグメント）** と **リンクビュー（Section Header / セクション）** の 2 層構造を持つ。OS カーネルの ELF ローダがプロセス起動時に参照するのは **Program Header のみ** であり、Section Header はリンカ・デバッガ・逆アセンブラ向けの情報である。

### 5.1 Program Header（`readelf -Wl`）の読み方

```text
  Type           Offset   VirtAddr           PhysAddr           FileSiz  MemSiz   Flg Align
  PHDR           0x000040 0x0000000000000040 0x0000000000000040 0x0002d8 0x0002d8 R   0x8
  LOAD           0x001000 0x0000000000001000 0x0000000000001000 0x0001c5 0x0001c5 R E 0x1000
  LOAD           0x002dd8 0x0000000000003dd8 0x0000000000003dd8 0x000258 0x000260 RW  0x1000
```

| 列名 | `Elf64_Phdr` フィールド | 意味と着目点 |
| :--- | :--- | :--- |
| `Type` | `p_type` | セグメント種別（下表参照） |
| `Offset` | `p_offset` | ファイル先頭からの開始バイト位置 |
| `VirtAddr` | `p_vaddr` | 実行時の仮想開始アドレス（PIE ではロードベースからの相対オフセット） |
| `PhysAddr` | `p_paddr` | 物理アドレス（通常の Linux ユーザ空間では `VirtAddr` と同値） |
| `FileSiz` | `p_filesz` | ファイル内に実データとして存在するバイト数 |
| `MemSiz` | `p_memsz` | メモリ上で占有する総バイト数。常に `FileSiz <= MemSiz` であり、差分はゼロ初期化領域（`.bss`）となる |
| `Flg` | `p_flags` | メモリ保護属性: `R`（`PF_R` 読取）、`W`（`PF_W` 書込）、`E`（`PF_X` 実行） |
| `Align` | `p_align` | 整列境界（通常 `0x1000`）。`PT_LOAD` では `Offset % Align == VirtAddr % Align` を満たす必要がある |

主な `Type`:
- `LOAD`（`PT_LOAD`）: 実行時にメモリへマップされる実体セグメント。`R E` がコード、`RW` がデータ、`R` がヘッダや定数を担う。
- `PHDR`（`PT_PHDR`）: Program Header Table 自身のファイル位置および仮想アドレスを示す。テーブルを移動した際はここも更新する。
- `INTERP`（`PT_INTERP`）: 動的リンカ（例: `/lib64/ld-linux-x86-64.so.2`）のパス文字列を指す。
- `DYNAMIC`（`PT_DYNAMIC`）: 動的リンク情報（`.dynamic` セクション）を指す。
- `GNU_STACK` / `GNU_RELRO`: スタックの実行可否（`RW` = NX 有効）および再配置後に読取専用化する領域を指定する。

出力下部の `Section to Segment mapping` は、どのセクションがどのインデックスのセグメント（`00`, `01`, ...）に包含されているかの対応表である（例: `resources/sample` の抜粋）。

```text
 Section to Segment mapping:
  Segment Sections...
   00                          # PT_PHDR（どのセクションにも属さないため空欄）
   02     .interp .dynsym ...  # PT_LOAD (R)  : 動的リンク用メタデータ
   03     .init .plt .text .fini # PT_LOAD (R E): 実行コード（woody の暗号化対象）
   04     .rodata .eh_frame    # PT_LOAD (R)  : 読取専用データ
   05     .dynamic .got .data .bss # PT_LOAD (RW) : 書込可能データ
```

- 同一の権限・ライフサイクルを持つ複数セクションが 1 つの `PT_LOAD` セグメントへ束ねられる。
- `woody` パック後に末尾へ追加される新規 `PT_LOAD` セグメントは、既存の Section Header に対応しないため空欄となる。

---

### 5.2 Section Header（`readelf -WS`）の読み方

```text
  [Nr] Name              Type            Address          Off    Size   ES Flg Lk Inf Al
  [14] .text             PROGBITS        0000000000001060 001060 000145 00  AX  0   0 16
  [24] .data             PROGBITS        0000000000004000 003000 000010 00  WA  0   0  8
  [25] .bss              NOBITS          0000000000004010 003010 000008 00  WA  0   0  1
```

| 列名 | `Elf64_Shdr` フィールド | 意味と着目点 |
| :--- | :--- | :--- |
| `[Nr]` | *(インデックス)* | セクション番号（`0` は常に空の `NULL` セクション） |
| `Name` | `sh_name` | `.shstrtab` 内の文字列オフセットから解決されたセクション名 |
| `Type` | `sh_type` | セクション種別（`PROGBITS`, `NOBITS`, `SYMTAB`, `DYNSYM`, `STRTAB`, `RELA`, `DYNAMIC` 等） |
| `Address` | `sh_addr` | メモリ配置時の仮想アドレス（メモリへ載らないセクションは `0`） |
| `Off` | `sh_offset` | ファイル先頭からのオフセット |
| `Size` | `sh_size` | セクションのバイト長 |
| `ES` | `sh_entsize` | 固定長テーブル（シンボル表・再配置表等）の 1 エントリサイズ（非テーブルは `0`） |
| `Flg` | `sh_flags` | 属性フラグ: `A`（メモリ割当 `SHF_ALLOC`）、`W`（書込可 `SHF_WRITE`）、`X`（実行可 `SHF_EXECINSTR`） |
| `Lk` / `Inf` | `sh_link` / `sh_info` | 関連セクション番号や補助情報（例: `.symtab` の `Lk` は対応する `.strtab` の番号を指す） |
| `Al` | `sh_addralign` | アライメント要件（バイト単位） |

主なセクションと注意点:
- `.text`（`PROGBITS`, `AX`）: 実行機械語。`woody_woodpacker` が暗号化する実行可能 `PT_LOAD` セグメント内に含まれる。
- `.rodata`（`PROGBITS`, `A`）: 文字列リテラルや定数データ。
- `.data`（`PROGBITS`, `WA`）: 初期値を持つグローバル・静的変数。
- `.bss`（`NOBITS`, `WA`）: ゼロ初期化されるグローバル・静的変数。**`NOBITS` はファイル上に実バイトを持たない**ため、`Size > 0` でも後続セクションの `Off` は進まない。
- `.plt` / `.got`（`.got.plt`）: 動的リンク関数の遅延解決・間接呼び出しテーブル。
- `.symtab` / `.strtab`: 静的シンボル表と文字列表（`strip -s` で削除される）。
- `.dynsym` / `.dynstr`: 動的リンク必須のシンボル表と文字列表（`strip` 後も残る）。

---

## 6. `woody` の基本検証手順

```bash
# 1. パック前後で ELF ヘッダおよび Program Header の差分を確認
diff -u <(readelf -h -Wl resources/sample) <(readelf -h -Wl woody)

# 2. 実行可能セクションが暗号化されていることを確認（元バイナリと逆アセンブル結果が異なる）
objdump -d -M intel -j .text woody | head -n 30

# 3. 追記されたスタブ + t_payload の生バイトを確認
#    （0x4000 は `readelf -Wl woody` で確認した新規 PT_LOAD の Offset に置換する）
xxd -s 0x4000 -l 256 woody
```
