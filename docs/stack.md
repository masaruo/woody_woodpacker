# x86-64 関数呼び出しにおけるスタックフレーム構造（プロローグ・エピローグとリターン機構）

x86-64（System V AMD64 ABI / Linux ELF64）において、`call`・プロローグ・エピローグ・`ret` がどのようにスタックフレームを構築・破棄し、制御を呼び出し元のリターンアドレスへ正確に復帰させるかを、命令のマイクロ操作レベルおよび具体的なメモリアドレス遷移図を用いて整理する。

---

## 1. 前提条件とアセンブリ記法の定義

### 1.1 メモリモデルとスタックの伸長方向

x86-64 のコールスタックは、仮想アドレス空間上の**高位アドレスから低位アドレス方向（下向き）**へ伸長する。

- データをスタックへ積む（`push`）とスタックポインタ `rsp` は**減少**（`-8` バイト）する。
- データをスタックから取り出す（`pop`）とスタックポインタ `rsp` は**増加**（`+8` バイト）する。
- 64 ビットモードにおける標準的なスタック要素幅（1 スロット）は 8 バイト（64 ビット / qword）である。

### 1.2 Intel/NASM 記法と AT&T/GAS 記法のオペランド順の相違

プロローグとエピローグの `mov` 命令は、使用するアセンブリ記法によってソースとデスティネーションの記述順が反転する。これが混同の主要因となるため、両者の対応を最初に明確化する。

| フェーズ | 意味（代入操作） | Intel / NASM 記法（`dst, src`） | AT&T / GAS 記法（`src, dst`） |
| :--- | :--- | :--- | :--- |
| プロローグ | `rbp ← rsp` | `mov rbp, rsp` | `mov %rsp, %rbp` |
| エピローグ | `rsp ← rbp` | `mov rsp, rbp` | `mov %rbp, %rsp` |

本リポジトリの `src/rc4.s`・`src/stub.s` は NASM（Intel 記法）で記述されているため、以降本文書ではすべて **Intel / NASM 記法（`dst, src`）** を採用する。`objdump -d` の既定出力は AT&T 記法であるため、Intel 記法で対照する場合は `objdump -d -M intel` を使用する。

---

## 2. 関与するレジスタと基本命令の厳密な意味論

### 2.1 主要レジスタの役割

| レジスタ | 名称 | 役割 |
| :--- | :--- | :--- |
| `rip` | Instruction Pointer | CPU が**次に実行する命令**の仮想アドレスを保持する。通常は命令実行ごとに命令長分だけ自動加算される。 |
| `rsp` | Stack Pointer | 現在のスタック先端（使用中の最も低いアドレス）を指す。`push`・`pop`・`call`・`ret` が暗黙的に読み書きする。 |
| `rbp` | Base Pointer（Frame Pointer） | 現在の関数フレームにおける**不動の基準点（アンカー）**を保持する。関数実行中に `rsp` が増減しても、`rbp` は固定値を維持する。 |

### 2.2 命令の等価マイクロ操作（64 ビットモード）

各命令がメモリおよびレジスタに対して行う操作を、C 風の疑似コードで厳密に定義する。

```text
push src:
    rsp = rsp - 8
    *(uint64_t *)rsp = src

pop dst:
    dst = *(uint64_t *)rsp
    rsp = rsp + 8

call target:
    rsp = rsp - 8
    *(uint64_t *)rsp = rip_next    ; call の直後に位置する命令のアドレス（リターンアドレス）
    rip = target                   ; 呼び出し先関数へジャンプ

ret:
    rip = *(uint64_t *)rsp         ; 現在の rsp が指す 8 バイトを無条件で rip へロード
    rsp = rsp + 8                  ; 実質的に「pop rip」と等価

leave:                             ; コンパイラがエピローグで用いる短縮命令（1 バイト）
    rsp = rbp                      ; mov rsp, rbp と等価
    rbp = *(uint64_t *)rsp         ; pop rbp と等価
    rsp = rsp + 8
```

---

## 3. リターンアドレスへ復帰する機構の本質

### 3.1 結論：`ret` はリターンアドレスを「探索」しない

制御が呼び出し元へ戻れる理由を理解する上で最も重要な事実は、**CPU（および `ret` 命令）は「どこにリターンアドレスが保存されているか」を記憶も探索もしない**という点である。

`ret` が実行する処理は、その瞬間に `rsp` が指しているアドレス `[rsp]` から 8 バイトを読み取り、それをそのまま `rip` に書き込んで `rsp += 8` とする操作（すなわち `pop rip`）のみである。

したがって、関数が正しく呼び出し元へ戻るための必要十分条件はただ 1 つである。

> **不変条件（Return Invariant）**:
> `ret` 命令が実行される直前の瞬間において、`rsp` が「`call` 命令によってリターンアドレスが書き込まれたメモリアドレス」と完全に一致していなければならない。

### 3.2 プロローグとエピローグが不変条件を保証する論理

`call`・プロローグ・関数本体・エピローグ・`ret` の 5 段階は、この不変条件を任意のローカル変数サイズやネスト呼び出しに対して機械的に成立させるための対称構造（LIFO: Last-In, First-Out）を形成する。

1. **`call callee`（ハードウェアによるリターンアドレス退避）**:
   呼び出し側が `call` を実行すると、`rsp` が `-8` され、その位置に次命令のアドレス（`return address`）が書き込まれる。このアドレスを $A_{\text{ret}}$ とおく。
2. **プロローグ `push rbp`（旧フレーム基準点の退避）**:
   `rsp` がさらに `-8` され、アドレス $A_{\text{ret}} - 8$ に呼び出し元の `rbp`（`saved rbp`）が保存される。この結果、メモリ上では以下の隣接関係が確定する。
   - `[A_ret - 8]` = `saved rbp`
   - `[A_ret + 0]` = `return address`
3. **プロローグ `mov rbp, rsp`（現フレーム基準点の固定）**:
   `rbp` に現在の `rsp`（$= A_{\text{ret}} - 8$）をコピーする。以降、関数本体で `sub rsp, N` や追加の `push` により `rsp` がどれだけ低位アドレスへ移動しても、**`rbp` は $A_{\text{ret}} - 8$ に固定され続ける**。したがって関数実行中、以下のオフセット関係は常に不変である。
   - `[rbp + 8]` = `return address`（$= [A_{\text{ret}}]$）
   - `[rbp + 0]` = `saved rbp`（$= [A_{\text{ret}} - 8]$）
   - `[rbp - k]` = ローカル変数・退避レジスタ
4. **エピローグ `mov rsp, rbp`（ローカル領域の一括破棄）**:
   関数本体の終了時、`rsp` を固定されていた `rbp`（$= A_{\text{ret}} - 8$）へ一挙に引き戻す。ローカル変数領域や作業領域のバイト列をゼロクリアする必要はなく、`rsp` を戻すだけで論理的に解放が完了する。この時点で `rsp` は**正確に `saved rbp` を指す**。
5. **エピローグ `pop rbp`（旧 `rbp` の復元と `rsp` の前進）**:
   `[rsp]`（$= [A_{\text{ret}} - 8]$）に保存されていた `saved rbp` を `rbp` レジスタへ戻すと同時に、`pop` の副作用として `rsp` が `+8` される。
   その結果、`rsp` は $(A_{\text{ret}} - 8) + 8 = A_{\text{ret}}$ となり、**必然的に `return address` の直上に着地する**。
6. **`ret`（`rip` の復元と `rsp` の原状回復）**:
   `[rsp]`（$= [A_{\text{ret}}]$）に存在する `return address` が `rip` へロードされ、`rsp` が `+8` されて $A_{\text{ret}} + 8$（`call` 実行前の元の `rsp`）へ戻る。次の命令フェッチサイクルでは、CPU はロードされた `rip` から呼び出し元の後続命令を実行する。

要するに、**`push rbp` が `return address` の 8 バイト下に `saved rbp` を配置し、`mov rsp, rbp` が `rsp` をその `saved rbp` へ戻し、`pop rbp` が `saved rbp` を取り除きながら `rsp` を `+8` 押し上げる**ことで、`ret` の目の前に `return address` が自動的に露出する構造になっている。

---

## 4. サンプルコードとステップ別メモリ遷移グラフ

### 4.1 想定するコードと仮想アドレス配置

以下の 2 つの関数（`caller` と `callee`）がメモリ上に配置され、`caller` が `callee` を呼び出すシナリオを追跡する。

```nasm
; --- caller (仮に 0x4010f0 付近に配置) ---
0x401100:  call callee        ; 5 バイト命令（次命令は 0x401105）
0x401105:  mov  rbx, rax      ; ★ 呼び出し後に戻ってくるべき場所（return address）

; --- callee (0x401200 に配置) ---
0x401200:  push rbp           ; [プロローグ 1] 呼び出し元の rbp を退避
0x401201:  mov  rbp, rsp      ; [プロローグ 2] 現フレームの基準点 rbp を確定
0x401204:  sub  rsp, 0x10     ; [本体] ローカル変数用に 16 バイト確保
0x401208:  mov  qword [rbp - 8],  0x1111   ; local_a = 0x1111
0x401210:  mov  qword [rbp - 16], 0x2222   ; local_b = 0x2222
0x401218:  mov  rax, 42       ; 戻り値を設定
0x40121f:  mov  rsp, rbp      ; [エピローグ 1] rsp を saved rbp へ戻す
0x401222:  pop  rbp           ; [エピローグ 2] 呼び出し元の rbp を復元し rsp += 8
0x401223:  ret                ; [リターン]     [rsp] を rip へ読み込み rsp += 8
```

初期条件（`0x401100` 実行直前）：
- `rip = 0x401100`
- `rsp = 0x7fffffffe020`（16 バイト整列済み）
- `rbp = 0x7fffffffe050`（`caller` 自身のフレーム基準点）

---

### 4.2 全 8 フェーズのメモリ・レジスタ遷移

図では上が**高位アドレス**、下が**低位アドレス**（スタックの伸長方向）である。

#### Phase 0: `call callee` 実行直前

```text
Registers:  rip = 0x401100   rsp = 0x7fffffffe020   rbp = 0x7fffffffe050

高アドレス
  0x7fffffffe028 | [ caller のローカルデータ ] |
  0x7fffffffe020 | [ caller のスタック先端   ] |  <-- rsp (caller のフレーム末尾)
  0x7fffffffe018 | (未使用領域)                |
  0x7fffffffe010 | (未使用領域)                |
  0x7fffffffe008 | (未使用領域)                |
  0x7fffffffe000 | (未使用領域)                |
低アドレス
```

#### Phase 1: `0x401100: call callee` 実行直後

CPU が次命令アドレス `0x401105` をスタックへプッシュし、`rip` を `0x401200` へ変更する。

```text
Registers:  rip = 0x401200   rsp = 0x7fffffffe018   rbp = 0x7fffffffe050

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |
  0x7fffffffe018 | 0x0000000000401105          |  <-- rsp  ★ return address
  0x7fffffffe010 | (未使用領域)                |
  0x7fffffffe008 | (未使用領域)                |
  0x7fffffffe000 | (未使用領域)                |
低アドレス
```

#### Phase 2: `0x401200: push rbp` 実行直後（プロローグ 1）

`caller` の `rbp`（`0x7fffffffe050`）をリターンアドレスの直下（`-8`）へ退避する。

```text
Registers:  rip = 0x401201   rsp = 0x7fffffffe010   rbp = 0x7fffffffe050

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |
  0x7fffffffe018 | 0x0000000000401105          |  ★ return address
  0x7fffffffe010 | 0x00007fffffffe050          |  <-- rsp  ★ saved rbp (caller の rbp)
  0x7fffffffe008 | (未使用領域)                |
  0x7fffffffe000 | (未使用領域)                |
低アドレス
```

#### Phase 3: `0x401201: mov rbp, rsp` 実行直後（プロローグ 2）

`rbp` を `0x7fffffffe010` へ更新する。これにより `callee` のスタックフレーム基準点が確定する。

```text
Registers:  rip = 0x401204   rsp = 0x7fffffffe010   rbp = 0x7fffffffe010

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |
  0x7fffffffe018 | 0x0000000000401105          |  [rbp + 8]  ★ return address
  0x7fffffffe010 | 0x00007fffffffe050          |  [rbp + 0]  <-- rsp, rbp  ★ saved rbp
  0x7fffffffe008 | (未使用領域)                |
  0x7fffffffe000 | (未使用領域)                |
低アドレス
```

#### Phase 4: 関数本体実行後（`sub rsp, 0x10` とローカル変数書き込み完了）

`rsp` は 16 バイト低位（`0x7fffffffe000`）へ移動するが、`rbp` は `0x7fffffffe010` に留まる。

```text
Registers:  rip = 0x40121f   rsp = 0x7fffffffe000   rbp = 0x7fffffffe010   rax = 42

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |
  0x7fffffffe018 | 0x0000000000401105          |  [rbp + 8]  ★ return address
  0x7fffffffe010 | 0x00007fffffffe050          |  [rbp + 0]  <-- rbp  ★ saved rbp
  0x7fffffffe008 | 0x0000000000001111          |  [rbp - 8]  local_a
  0x7fffffffe000 | 0x0000000000002222          |  [rbp - 16] <-- rsp  local_b
低アドレス
```

#### Phase 5: `0x40121f: mov rsp, rbp` 実行直後（エピローグ 1）

`rsp` を `rbp`（`0x7fffffffe010`）へ戻す。`0x7fffffffe008`・`0x7fffffffe000` の値はメモリ上に残存するが、`rsp` より低位となったためスタック外（無効領域）とみなされる。

```text
Registers:  rip = 0x401222   rsp = 0x7fffffffe010   rbp = 0x7fffffffe010

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |
  0x7fffffffe018 | 0x0000000000401105          |  [rbp + 8]  ★ return address
  0x7fffffffe010 | 0x00007fffffffe050          |  <-- rsp, rbp  ★ saved rbp
  0x7fffffffe008 | (0x1111: 解放済み残骸)      |
  0x7fffffffe000 | (0x2222: 解放済み残骸)      |
低アドレス
```

#### Phase 6: `0x401222: pop rbp` 実行直後（エピローグ 2）

`[0x7fffffffe010]` の値（`0x7fffffffe050`）が `rbp` へ復元され、`rsp` が `+8` されて `0x7fffffffe018` になる。
**この瞬間に `rsp` がリターンアドレスを指す状態が完成する。**

```text
Registers:  rip = 0x401223   rsp = 0x7fffffffe018   rbp = 0x7fffffffe050  (caller の rbp 復元)

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |
  0x7fffffffe018 | 0x0000000000401105          |  <-- rsp  ★ return address がスタック先端に出現
  0x7fffffffe010 | (0x7fffffffe050: 解放済み)  |
  0x7fffffffe008 | (0x1111: 解放済み)          |
  0x7fffffffe000 | (0x2222: 解放済み)          |
低アドレス
```

#### Phase 7: `0x401223: ret` 実行直後（リターン完了）

`ret` が `[0x7fffffffe018]`（`0x401105`）を `rip` へ読み込み、`rsp` を `+8` して `0x7fffffffe020` とする。

```text
Registers:  rip = 0x401105   rsp = 0x7fffffffe020   rbp = 0x7fffffffe050   rax = 42

高アドレス
  0x7fffffffe020 | [ caller のスタック先端   ] |  <-- rsp  (Phase 0 と完全一致)
  0x7fffffffe018 | (0x401105: 解放済み)        |
  0x7fffffffe010 | (0x7fffffffe050: 解放済み)  |
低アドレス
```

`rip` は `0x401105`（`caller` 内の `mov rbx, rax`）を指し、`rsp`・`rbp` ともに Phase 0 と完全に同一の状態へ復帰している。

---

### 4.3 全フェーズ要約表

| Phase | 実行命令 | `rip`（実行後） | `rsp`（実行後） | `rbp`（実行後） | `[rsp]` が指す内容 |
| :---: | :--- | :--- | :--- | :--- | :--- |
| 0 | （`call` 直前） | `0x401100` | `0x...e020` | `0x...e050` | `caller` のスタック先端 |
| 1 | `call callee` | `0x401200` | `0x...e018` | `0x...e050` | **`return address` (`0x401105`)** |
| 2 | `push rbp` | `0x401201` | `0x...e010` | `0x...e050` | `saved rbp` (`0x...e050`) |
| 3 | `mov rbp, rsp` | `0x401204` | `0x...e010` | `0x...e010` | `saved rbp` (`0x...e050`) |
| 4 | `sub rsp, 0x10` 等 | `0x40121f` | `0x...e000` | `0x...e010` | `local_b` (`0x2222`) |
| 5 | `mov rsp, rbp` | `0x401222` | `0x...e010` | `0x...e010` | `saved rbp` (`0x...e050`) |
| 6 | `pop rbp` | `0x401223` | `0x...e018` | `0x...e050` | **`return address` (`0x401105`)** |
| 7 | `ret` | **`0x401105`** | `0x...e020` | `0x...e050` | `caller` のスタック先端 |

---

## 5. 多重呼び出し（ネスト）とフレームポインタの連結リスト

関数呼び出しが `decrypt` → `ksa` → `modulo` のように入れ子（ネスト）になる場合、各フレームは低位アドレス側へ積み重なり、各フレームの `[rbp]`（`saved rbp`）が 1 つ外側のフレームの `rbp` を指す**単方向連結リスト（フレームチェーン）**を形成する。

```text
高アドレス
  +-------------------------------------+
  |  decrypt のフレーム                  |
  |    ...                              |  <--+ (saved rbp によるリンク)
  +-------------------------------------+     |
  |  return addr (decrypt 内へ戻る)      |     |  [ksa の rbp + 8]
  |  saved rbp (decrypt の rbp)         | ----+  <-- ksa 実行時の rbp
  |  ksa の退避レジスタ / ローカル領域    |     ^
  +-------------------------------------+     |
  |  return addr (ksa 内へ戻る)          |     |  [modulo の rbp + 8]
  |  saved rbp (ksa の rbp)             | ----+  <-- 現在の rbp (modulo 実行中)
  |  modulo の退避レジスタ / ローカル領域 |        <-- 現在の rsp
  +-------------------------------------+
低アドレス
```

この連結構造には 2 つの重要な帰結がある。

1. **再帰的・段階的な巻き戻し**: `modulo` がエピローグ＋`ret` を実行すると、`rbp` は自動的に `ksa` の `rbp` へ戻り、`rip` は `ksa` の次命令へ戻る。続いて `ksa` がエピローグ＋`ret` を実行すると、`rbp` は `decrypt` の `rbp` へ戻り、`rip` は `decrypt` へ戻る。何段ネストしても同一の局所手順のみで安全に復帰する。
2. **デバッガによるスタックトレース（Unwinding）**: `gdb` の `bt`（backtrace）やプロファイラのコールスタック採取は、現在の `rbp` を起点として `rbp_next = *(uint64_t *)rbp` と `ret_addr = *(uint64_t *)(rbp + 8)` を再帰的に辿ることで、実行中の全呼び出し履歴を復元する（`-fomit-frame-pointer` 有効時は DWARF `.eh_frame` の CFI 情報を用いて代替する）。

---

## 6. 本リポジトリ（`src/rc4.s`・`src/stub.s`）との対応

本プロジェクトの `src/rc4.s` では、すべてのサブルーチン（`swap`, `init_state`, `modulo`, `ksa`, `rc4`）が以下のマクロを用いてスタックフレームと callee-saved レジスタを管理している。

```nasm
; src/rc4.s (抜粋)
%macro PROLOGUE 0
    push rbp
    mov rbp, rsp
%endmacro

%macro EPILOGUE 0
    mov rsp, rbp
    pop rbp
%endmacro

%macro PUSH_CALLEE_SAVED 0
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub  rsp, 8        ; 5 レジスタ (40 B) + パディング (8 B) = 48 B (16 の倍数)
%endmacro

%macro POP_CALLEE_SAVED 0
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
%endmacro
```

### 6.1 `src/rc4.s` サブルーチン実行中のスタックレイアウト

たとえば `ksa` が `PROLOGUE` と `PUSH_CALLEE_SAVED` を実行した直後のフレーム構造は以下の通りである。

```text
高アドレス
  [rbp + 8]   return address (call ksa の次命令)
  [rbp + 0]   saved rbp                            <-- rbp
  [rbp - 8]   saved rbx
  [rbp - 16]  saved r12
  [rbp - 24]  saved r13
  [rbp - 32]  saved r14
  [rbp - 40]  saved r15
  [rbp - 48]  8 バイト整列パディング (sub rsp, 8)   <-- rsp
低アドレス
```

### 6.2 終了処理の順序と `sub rsp, 8` の設計意図

1. **`POP_CALLEE_SAVED` を `EPILOGUE` より前に実行する必然性**:
   `rc4.s` の各関数末尾は `POP_CALLEE_SAVED` → `EPILOGUE` → `ret` の順に記述されている。もし `EPILOGUE` 内の `mov rsp, rbp` を先に実行すると、`rsp` が退避済みレジスタ群を飛び越えて `[rbp + 0]` まで戻ってしまうため、その後の `pop r15..rbx` が誤って `saved rbp` や `return address` を消費してフレームを破壊する。`POP_CALLEE_SAVED` を先に実行することで `rsp` がちょうど `rbp` に一致する位置まで復帰し、その後の `EPILOGUE`（`mov rsp, rbp; pop rbp`）と `ret` が正常に完結する。
2. **System V AMD64 ABI の 16 バイトスタック整列**:
   System V AMD64 ABI は、`call` 命令を実行する**直前**に `rsp % 16 == 0` であることを要求する（SSE/AVX の整列メモリアクセス命令 `movaps` 等が 16 バイト境界違反で `#GP` / `SIGSEGV` を発生させるため）。
   - `call` 直前に `rsp % 16 == 0` であれば、`call`（`-8`）と `PROLOGUE` の `push rbp`（`-8`）の合計 `-16` により、`PROLOGUE` 完了時点で再び `rsp % 16 == 0` となる。
   - `PUSH_CALLEE_SAVED` は 5 本のレジスタ（40 バイト）を退避するが、`40 % 16 == 8` であるため、そのまま内部から `call modulo` や `call swap` を行うと 16 バイト整列が崩れる。そこで `sub rsp, 8` を追加して合計消費量を **48 バイト（`16 × 3`）** に揃えている。
   - （補足）`src/stub.s` の `PUSH_VOLATILE_REG` は 9 本（72 バイト）をプッシュするため、`_start` 開始時の `rsp % 16 == 0` に対して 8 バイトずれた状態で `init_state` / `ksa` / `rc4` を呼んでいる。`rc4.s` 内部では 16 バイト整列を要求する SSE 命令も libc 呼び出しも行わないため実害は生じないが、libc 関数等を呼ぶ場合は `PUSH_VOLATILE_REG` 側にも 8 バイトのパディング（計 80 バイト）が必要となる。

---

## 7. 不変条件が破綻した場合の挙動（検証視点）

「`ret` は `[rsp]` を無条件に `rip` へロードするだけである」という事実を確認する最も明確な思考実験は、不変条件が破られたケースの追跡である。

1. **`push` と `pop` の不一致（かつ `mov rsp, rbp` を行わない場合）**:
   関数内で `push rax` を 1 回余分に行ったまま `pop rbp; ret` を実行すると、`pop rbp` は退避した `rax` を `rbp` へ読み込み、`ret` は `saved rbp`（スタック上のデータアドレス）を命令アドレスとして `rip` へロードする。その結果、CPU はスタック領域（通常 `NX` ビットにより実行不可）から命令をフェッチしようとして即座に `SIGSEGV`（Segmentation Fault）を発生させる。
   ※ `mov rsp, rbp` を含む標準エピローグを用いていれば、関数本体での `rsp` のずれは `rbp` へのリセットにより吸収される。
2. **スタックバッファオーバーフロー（`[rbp + 8]` の上書き）**:
   ローカル変数（`[rbp - k]`）に対して境界外書き込みを高位アドレス方向へ行うと、`[rbp + 0]`（`saved rbp`）および `[rbp + 8]`（`return address`）が任意のバイト列で上書きされる。この場合でも `ret` は値の正当性を検証せず、上書きされたアドレスへそのままジャンプする。古典的なスタック破壊攻撃および ROP（Return-Oriented Programming）は、まさにこの `ret = pop rip` というハードウェア仕様の機械的単純性を利用している。
