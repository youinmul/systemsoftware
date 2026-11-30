# RV32IM 최소 기능 어셈블러 (C++)

RV32I + M + Zicsr(정수 명령 56개)와 가상 명령, 지시어를 지원하는 어셈블러입니다.
링커와 재배치 없이 `.s` 한 파일을 읽어, CPUlator `rv32-de10-lite`의 `0x00010000`에 로드할
raw 바이너리(`.bin`)와 리스팅(`.lst`)을 만듭니다.

- 소스: `asm.cpp` (C++17, 표준 라이브러리만 사용, 파일 하나)
- 수업 예제 4개(`examples/asm_example1~4.s`)를 모두 어셈블하고 CPUlator에서 실행해 확인했습니다.

## 사용법

```
g++ -std=c++17 -o asm asm.cpp            # (Visual Studio: cl /EHsc /std:c++17 /utf-8 asm.cpp)
.\asm prog.s                              # prog.bin, prog.lst 생성
.\asm prog.s -o out.bin -l out.lst        # 출력 이름 지정
.\asm                                     # 인자 없이 실행하면 자체 단위 테스트
```

오류가 하나라도 있으면 `파일:줄번호: 메시지`를 출력하고 `.bin`을 만들지 않습니다.

## 파일 구성

| 경로 | 설명 |
|---|---|
| `asm.cpp` | 어셈블러 본체와 자체 단위 테스트 |
| `README.md` | 이 문서 |
| `예제1.png` | 예제1번 실행 모습 |
| `예제2.png` | 예제2번 실행 모습 |
| `예제3.png` | 예제3번 실행 모습 |
| `예제4.png` | 예제4번 실행 모습 |


## 어셈블러 동작

### 구조 (two-pass)

| 단계 | 하는 일 |
|---|---|
| 파싱 | 한 줄을 `[라벨:] [명령/지시어 피연산자] [# 주석]`로 분리. 따옴표 안의 `#`, `,`는 구분자로 보지 않음 |
| Pass 1 | 영역(.text/.data/.bss)별 위치 카운터로 크기 계산, 라벨은 (영역, 오프셋)으로 기록, `.equ`는 값을 바로 등록. `li`는 값에 따라 4 또는 8바이트, `la`는 8바이트 |
| 레이아웃 확정 | `_data_start` = text 끝을 16바이트로 올림, `_bss_start` = data 끝을 16바이트로 올림, 라벨 주소 = 영역 시작 + 오프셋 |
| Pass 2 | 라벨 주소를 알고 있는 상태에서 인코딩. 분기와 `jal`은 PC 상대 오프셋을 구하고 범위와 짝수 여부를 검사 |
| 출력 | `.bin` = text ‖ 0 패딩 ‖ data (bss 제외), `.lst` = 주소, 기계어, 소스, 심볼 표(T/D/B, 상수는 `=`, `.globl`은 G) |

전방 참조(뒤에 정의된 라벨)를 처리하려고 두 번 읽습니다.

### 메모리 배치

```
0x00010000  .text (첫 명령 = 진입점)
            ... 16바이트 올림 ...
_data_start .data
            ... 16바이트 올림 ...
_bss_start  .bss (파일에 없음)
_bss_end
0x00040000  _stack_top
```

미리 정의된 심볼: `TEXT_START`, `_data_start`, `_bss_start`, `_bss_end`, `_stack_top`

### 핵심 구현

- 포맷별 인코더 `encodeR/I/S/B/U/J`. S, B, J는 즉시값을 비트 마스크와 시프트로 조각내어 배치
- `li`: -2048~2047이면 `addi` 1개, 그 외에는 항상 `lui + addi` 2개. 하위 12비트가 음수로 읽히는 만큼 `hi = (v + 0x800) >> 12`로 보정
- `la`: PC 상대로 `auipc + addi`. `delta = 라벨 주소 - auipc의 주소`
- 가상 명령은 진짜 명령으로 치환해서 같은 인코더를 사용 (`expandPseudo`)
- 수식 계산기: `+ - * / % << >> & | ^ ~ ( )`, 숫자, 문자 상수, `.equ` 이름과 라벨 사용 가능

### 지원 범위

- 과제 표의 명령 56개, 가상 명령, 지시어(`.text .data .bss .globl/.global .equ .byte .half .word .ascii .asciz .space .align`)
- 수업 예제를 위해 추가한 것: 수식, `csrs/csrc/csrwi`, `bltz/bgtz/bgez/blez`, `seqz/snez/sltz/sgtz/tail`, 문자열 이스케이프 `\r \b \a \xHH`
- 과제 PDF와 다르게 처리한 곳
  - `jal label`은 PDF 표에는 `jal a0, label`로 적혀 있으나 표준에 따라 `jal ra, label`로 처리
  - `beq a0, a1, +8`처럼 부호가 붙은 숫자는 PC 상대 오프셋으로 해석
- 미지원(오류 처리): 실수, 원자, 압축 명령, `.section`, `%hi/%lo`, 지역 라벨 `1b/1f` 등

## 검증 과정

### 1. 자체 단위 테스트
`.\asm`을 인자 없이 실행하면 명령별 기계어와 오류 케이스를 검사합니다.
PDF에 나온 값(`sw t0, 8(sp)` = `0x00512423`, `beq a0, a1, +8` = `0x00B50463`,
`li t0, 0x12345FFF` = `lui 0x12346` + `addi -1`, 19쪽 리스팅 등)과 비교합니다.
결과: **OK 146개, FAIL 0개** 

<details>
<summary>실행 결과 전체 보기 (마지막의 "리스팅"은 출력 형식 예시)</summary>

```text
OK   0x00B502B3  add t0, a0, a1
OK   0x40B502B3  sub t0, a0, a1
OK   0x02B50533  mul a0, a0, a1
OK   0xFF010113  addi sp, sp, -16
OK   0x80050513  addi a0, a0, -2048
OK   0x7FF50513  addi a0, a0, 2047
OK   0x0FF57293  andi t0, a0, 0xFF
OK   0x04100293  addi t0, zero, 'A'
OK   0x00500293  addi t0, zero, 0b101
OK   0x01F29293  slli t0, t0, 31
OK   0x0032D293  srli t0, t0, 3
OK   0x4032D293  srai t0, t0, 3
OK   0x00C12083  lw ra, 12(sp)
OK   0x00052283  lw t0, (a0)
OK   0x00054283  lbu t0, 0(a0)
OK   0xFFC42283  lw t0, -4(s0)
OK   0x00008067  jalr x0, 0(ra)
OK   0x00512423  sw t0, 8(sp)
OK   0x00732023  sw t2, 0(t1)
OK   0x0072A023  sw t2, 0(t0)
OK   0xFE512E23  sw t0, -4(sp)
OK   0x00550023  sb t0, 0(a0)
OK   0x00B51123  sh a1, 2(a0)
OK   0x00552023  sw t0, (a0)
OK   0xFF2002B7  lui t0, 0xFF200
OK   0x00040137  lui sp, 0x40
OK   0x00000317  auipc t1, 0
OK   0x123462B7  lui t0, 0x12346
OK   0x00010297  auipc t0, 0x10
OK   0xFFFFF2B7  lui t0, 0xFFFFF
OK   0xFFFFF537  lui a0, -1
OK   0x00000073  ecall
OK   0x00100073  ebreak
OK   0x0FF0000F  fence
OK   0x30200073  mret
OK   0x10500073  wfi
OK   0x30529073  csrrw x0, mtvec, t0
OK   0x30046073  csrrsi x0, mstatus, 8
OK   0x30047073  csrrci x0, mstatus, 8
OK   0xF1402373  csrrs t1, mhartid, x0
OK   0x3045B573  csrrc a0, mie, a1
OK   0x3402D573  csrrwi a0, mscratch, 5
OK   0x300022F3  csrrs t0, 0x300, x0
OK   0x00000013  nop
OK   0x00058513  mv a0, a1
OK   0xFFF5C513  not a0, a1
OK   0x40B00533  neg a0, a1
OK   0x00008067  ret
OK   0x00028067  jr t0
OK   0x00050063  beqz a0, +0
OK   0x00051063  bnez a0, +0
OK   0x00A5C063  bgt a0, a1, +0
OK   0x00A5D063  ble a0, a1, +0
OK   0x00A5E063  bgtu a0, a1, +0
OK   0x00A5F063  bleu a0, a1, +0
OK   0x342022F3  csrr t0, mcause
OK   0x30529073  csrw mtvec, t0
OK   0x30046073  csrsi mstatus, 8
OK   0x30047073  csrci mstatus, 8
OK   프로그램: call / ret / jal label
OK   0x00B50463  beq a0, a1, +8
OK   0xFF1FF06F  j -16
OK   0x001000EF  jal ra, +2048
OK   프로그램: 전방/후방 참조
OK   프로그램: 카운트다운 루프
OK   프로그램: PDF 19쪽 루프(j loop)
OK   프로그램: li 12비트 이내 (1개)
OK   프로그램: li 큰 값 (lui+addi)
OK   프로그램: li _stack_top
OK   프로그램: li 0xFF200000
OK   프로그램: li 2048 경계
OK   프로그램: li 0xFFFFFFFF = -1
OK   프로그램: li 0x80000000
OK   프로그램: li 가 2개일 때 뒤 라벨 주소
OK   프로그램: li 가 1개일 때 뒤 라벨 주소
OK   프로그램: PDF 19쪽 리스팅 (li, la, j)
OK   프로그램: la 뒤쪽 라벨
OK   프로그램: la 거리 +0x800 (auipc hi=1, addi lo=-2048)
OK   프로그램: 수식: 우선순위 2+3*4
OK   프로그램: 수식: (1<<16)|(1<<18)
OK   프로그램: 수식: 0x80000000 | 16
OK   프로그램: 수식: -'a' + 10
OK   프로그램: 수식: .equ 끼리 계산
OK   프로그램: 수식: 메모리 오프셋 (4*2)(sp)
OK   프로그램: csrs mie, t0
OK   프로그램: bltz/bgtz/bgez/blez
OK   프로그램: seqz/snez
OK   프로그램 오류: 수식: 괄호 안 닫힘  -> 1: 닫는 괄호가 없음: '(1 << 2'
OK   프로그램 오류: 수식: 0 으로 나눔  -> 1: 0으로 나눔
OK   프로그램 오류: 수식: 식이 불완전  -> 1: 식이 불완전함: '1 +'
OK   프로그램 오류: li 범위 초과  -> 1: 32비트 범위 초과: 4294967296
OK   프로그램 오류: li 미정의 심볼  -> 1: 미정의 심볼: 'abc'
OK   프로그램 오류: la 미정의 라벨  -> 1: 미정의 심볼: 'nowhere'
OK   프로그램 오류: li 피연산자 부족  -> 1: 'li' 는 피연산자 2개 필요 (현재 1개)
OK   영역 바이트: 데이터 지시어
OK   영역 바이트: 문자열 이스케이프
OK   영역 바이트: 문자열 안의 # 와 쉼표
OK   영역 바이트: .word 에 라벨과 .equ
OK   영역 바이트: 영역 이어 붙이기 (.text/.data 번갈아)
OK   영역 바이트: .space 는 0 으로
OK   영역 바이트: .bss 는 파일에 없고 크기만 예약
OK   영역 바이트: text 뒤 16바이트 패딩, data 이어붙임
OK   프로그램: _data_start 심볼
OK   프로그램: .equ 작은 값 -> li 1개
OK   프로그램: .equ 큰 값 -> li 2개
OK   프로그램: 첫 줄에 지시어가 없으면 .text
OK   영역 바이트: PDF 21쪽 예제 text
OK   프로그램: PDF 21쪽 예제 명령어
OK   프로그램 오류: .bss 에 .word  -> 2: .bss 에는 .word 를 쓸 수 없음 (.space 만 허용)
OK   프로그램 오류: .bss 에 명령  -> 2: .bss 에는 명령을 둘 수 없음
OK   프로그램 오류: .equ 재정의  -> 2: 'A' 재정의 불가
OK   프로그램 오류: 라벨과 .equ 이름 충돌  -> 2: 'A' 재정의 불가
OK   프로그램 오류: 미리 정의된 심볼 재정의  -> 1: '_stack_top' 재정의 불가
OK   프로그램 오류: 지원하지 않는 지시어  -> 1: 지원하지 않는 지시어: '.section'
OK   프로그램 오류: .byte 범위 초과  -> 2: .byte 값 범위 초과 (-128~255): 256
OK   프로그램 오류: .half 범위 초과  -> 2: .half 값 범위 초과 (-32768~65535): 70000
OK   프로그램 오류: .asciz 따옴표 없음  -> 2: 문자열은 "..." 형식이어야 함: 'hello'
OK   프로그램 오류: .space 음수  -> 2: .space 크기 범위 오류: -1
OK   프로그램 오류: 정렬 안 된 명령  -> 2: 명령이 4바이트 경계에 있지 않음 (.align 2 필요)
OK   프로그램 오류: .word 미정의 심볼  -> 2: 미정의 심볼: 'nowhere'
OK   프로그램 오류: .equ 가 라벨을 참조  -> 2: .equ 값은 숫자나 앞에서 정의한 상수여야 함: 'x'
OK   프로그램 오류: 미정의 라벨  -> 1: 미정의 라벨: 'nowhere'
OK   프로그램 오류: 중복 라벨  -> 2: 중복 라벨/심볼 'a'
OK   프로그램 오류: 홀수 오프셋  -> 1: 오프셋이 홀수: 3
OK   프로그램 오류: 분기 거리 초과  -> 1: 분기/점프 거리 초과 (4096)
OK   프로그램 오류: jal 거리 초과  -> 1: 분기/점프 거리 초과 (1048576)
OK   오류: 'mv' 는 피연산자 2개 필요 (현재 1개)  <- mv a0
OK   오류: 'nop' 는 피연산자 0개 필요 (현재 1개)  <- nop a0
OK   오류: 'ret' 는 피연산자 0개 필요 (현재 1개)  <- ret a0
OK   오류: 'bgt' 는 피연산자 3개 필요 (현재 2개)  <- bgt a0, a1
OK   오류: 'ecall' 는 피연산자 0개 필요 (현재 1개)  <- ecall a0
OK   오류: 5비트 상수 범위 초과 (0~31): 32  <- csrrsi x0, mstatus, 32
OK   오류: 미정의 심볼: 'foo'  <- csrrw x0, foo, t0
OK   오류: CSR 번호 범위 초과 (0~0xFFF): 4096  <- csrrw x0, 0x1000, t0
OK   오류: 20비트 즉시값 범위 초과 (0~0xFFFFF): 1048576  <- lui t0, 0x100000
OK   오류: 'lui' 는 피연산자 2개 필요 (현재 1개)  <- lui t0
OK   오류: 즉시값 범위 초과 (-2048~2047): 2048  <- sw t0, 2048(sp)
OK   오류: 메모리 피연산자는 imm(rs1) 형식이어야 함: '8'  <- sw t0, 8
OK   오류: 즉시값 범위 초과 (-2048~2047): 5000  <- addi t0, t0, 5000
OK   오류: 즉시값 범위 초과 (-2048~2047): -2049  <- addi t0, t0, -2049
OK   오류: shamt 범위 초과 (0~31): 32  <- slli t0, t0, 32
OK   오류: 즉시값 범위 초과 (-2048~2047): 4096  <- lw t0, 4096(sp)
OK   오류: 메모리 피연산자는 imm(rs1) 형식이어야 함: '4 sp'  <- lw t0, 4 sp
OK   오류: 미정의 심볼: 'abc'  <- addi t0, t0, abc
OK   오류: 'addi' 는 피연산자 3개 필요 (현재 2개)  <- addi t0, t0
OK   오류: 잘못된 레지스터: 'x32'  <- lw x32, 0(sp)

---- 리스팅 ----
; text  0x00010000 ~ 0x0001002C (44 bytes)
; data  0x00010030 ~ 0x00010039 (9 bytes)
; bss   0x00010040 ~ 0x000100C0 (128 bytes, 파일에 없음)
; bin 크기 57 bytes

                  .equ LEDR, 0xFF200000
                  .globl _start
                  .text
00010000 00040137 _start: li sp, _stack_top
00010004 00010113
00010008 FF2002B7         li t0, LEDR
0001000C 00028293
00010010 00000317         la t1, count
00010014 02030313
00010018 00032383 loop:   lw t2, 0(t1)
0001001C 00138393         addi t2, t2, 1
00010020 00732023         sw t2, 0(t1)
00010024 0072A023         sw t2, 0(t0)
00010028 FF1FF06F         j loop
                  .data
00010030 00000000 count:  .word 0
00010034 72746F73 msg:    .asciz "rtos"
00010038 00
                  .bss
00010040 (bss)    buf:    .space 128

SYMBOLS
TEXT_START       00010000 =
_start           00010000 T G
loop             00010018 T
_data_start      00010030 =
count            00010030 D
msg              00010034 D
_bss_start       00010040 =
buf              00010040 B
_bss_end         000100C0 =
_stack_top       00040000 =
LEDR             FF200000 =
```

</details>

### 2. 어셈블 결과와 CPUlator 로드 크기

| 예제 | 어셈블러 출력 | CPUlator `Loaded N bytes` | 일치 |
|---|---|---|---|
| 1 스톱워치 | 716 bytes (text 680, data 28) | 716 | O |
| 2 반응 속도 | 796 bytes (text 664, data 124) | 796 | O |
| 3 공 튀기기 | 884 bytes (text 800, data 84) | 884 | O |
| 4 명령 해석기 | 2380 bytes (text 1916, data 460) | 2380 | O |

### 3. Disassembly와 `.lst` 한 줄씩 비교
CPUlator의 Disassembly 화면(Opcode 열)과 `.lst`의 기계어를 같은 주소끼리 직접 비교했습니다.
R/I/S/B/U/J, CSR, `li`/`la` 확장 명령이 포함되도록 예제별로 여러 줄을 확인했고 모두 일치했습니다.
처음부터 끝까지 직접 비교했습니다.

예제 3의 변수 영역(`PIXBUF`, `OLDX`, `OLDY`)은 프로그램 실행 중에 값이 바뀌므로
초기 `.lst` 값과 화면 값이 다른 것이 정상입니다. 명령어 영역과 상수는 모두 일치했습니다.

추가로, AI가 CPUlator 스크린샷에서 읽은 Disassembly 기계어를 `.bin`과 주소별로 스크립트로 대조했습니다.

| 예제 | 대조한 개수 | 일치 | 비고 |
|---|---|---|---|
| 1 | 25 | 25 | |
| 2 | 24 | 24 | |
| 3 | 17 | 12 | 나머지 5개는 변수 영역(`PIXBUF`, `OLDX`, `OLDY`), 실행 중 값이 바뀜 |
| 4 | 25 | 25 | |
| 합계 | 91 | 86 | |

(캡처: `images/` 폴더 또는 아래에 첨부) [예제 1~4 캡처 첨부]

### 4. CPUlator 실행 확인

| 예제 | 확인한 동작 |
|---|---|
| 1 | 7-segment에 분:초:1/100초가 올라가고, KEY0로 시작/정지, LED0이 동작 상태를 표시 |
| 2 | JTAG UART에 `Reaction time: N ms`, 너무 일찍 누르면 `FAIL: too early!`, 7-segment에 시간 표시 |
| 3 | VGA 화면에서 공이 움직이고 문자 버퍼에 글자가 표시됨 |
| 4 | `help`, `led`, `hex`, `timer` 명령에 응답, 7-segment와 LED 동작 |

예제 1,2의 동작을 확인하고 동영상을 찍었습니다.

동작 영상: https://youtu.be/XzZw3x0qDKU

## 에러와 수정 내역

| 증상 | 원인 | 수정 | 발견 |
|---|---|---|---|
| `sw`가 "지원하지 않는 명령"으로 나옴 | 스토어 처리 블록이 `assembleLine` 끝의 `throw` 뒤에 들어가 실행되지 않음 | 블록을 `throw` 앞으로 이동 | 직접 실행 |
| `.equ N, 3*4+2` 값이 5 | 식 평가에서 `*` 처리가 빠짐 | 곱셈 추가, 테스트 추가 | 테스트 |
| `li t0, 0xFFFFFFFF`에서 Pass 1과 Pass 2의 크기가 어긋남 | Pass 1은 4294967295로, Pass 2는 -1로 판단 | Pass 1에도 같은 32비트 정규화 적용 | 테스트 |
| 테스트 한 건이 FAIL (`csrrc a0, mie, a1`) | 코드가 아니라 손으로 계산한 기댓값의 자리올림 오류 | 기댓값 정정 | 테스트 |
| 예제 4가 어셈블되지 않음 (`\b`) | 문자열 이스케이프 `\b` 미지원 | `\r \b \a \xHH` 추가 | 예제 실행 |
| 예제에서 수식, `csrs`, `bltz` 등이 오류 | 해당 문법과 가상 명령 미구현 | 수식 계산기와 가상 명령 추가 | 예제 실행 |
| `.\asm`이 인식되지 않음 | PowerShell 위치가 `asm.exe`가 있는 폴더가 아니었음 | `cd`로 폴더 이동 후 실행 | 직접 확인 |
| 예제를 바꿔 실행하면 이전 예제의 상태가 남아 오동작 | `.bin`을 새로 로드해도 CPU와 장치(타이머, 인터럽트 설정)는 초기화되지 않음 | 예제마다 페이지를 새로고침한 뒤 로드 | 직접 확인 |

## AI 사용 기록

- 사용한 AI: Claude (Anthropic)
- 진행 방식
  - AI에게 과제 PDF를 제공해서 어떻게 구현해야 쉬운지 순서를 물어봄  
  - 구현 순서는 AI가 제안했습니다: R-type, 레지스터 이름, 한 줄 어셈블, I/S/U-type,
    B/J-type과 two-pass(라벨), 시스템/CSR, 가상 명령, `li`/`la`, 지시어와 `.data`/`.bss`,
    수식과 파일 입출력
  - 첫 단계인 R-type 인코더(`encodeR`)는 직접 작성했고 AI의 리뷰를 받았습니다.
  - 이후 단계들은 어떻게 코드를 작성해야 하는지 설명을 듣고 제가 최대한 구현을 해보고 막힌 부분은 AI의 도움을 받았습니다. 그후 저는 코드를 받아 컴파일하고, 실행해서 오류를
    확인하고(위 에러 표 참고), CPUlator에 로드해 검증하고, 예제 실행과 영상 촬영을 했습니다.
- 초기 생성/검증 프롬프트: 아래에 첨부

처음에 pdf를 주고 과제를 도와 달라고 함

| 단계 | 프롬프트 | 결과 |
|---|---|---|
|1|이 과제 처음을 어떤 방식으로 시작해야 할까|작은 것부터 돌아가게 만들고, 한 번에 하나씩 확장하는 게 좋아요. 처음부터 전체 구조를 잡으려 하면 막히기 쉬워요.

0. 먼저 읽고 정하기 (코드 없이, 30분)

언어를 정하세요. 문자열 처리와 비트 연산이 편한 Python을 추천해요.
PDF 5~10쪽의 인코딩 표(R/I/S/B/U/J)를 훑어 보세요. 이 과제의 핵심은 이 표를 코드로 옮기는 거예요.

1단계: 명령 한 줄 → 32비트 정수

파일 읽기는 나중에 하고, encode("add t0, a0, a1")이 0x00B502B3을 돌려주는지부터 확인하세요.
해야 할 일은 레지스터 이름을 번호로 바꾸는 표(t0→5)와 R-type 비트 조립(funct7<<25 | rs2<<20 | ...)이에요.
정답은 PDF에 있는 예시 값(0x00512423, 0x00B50463)이나 CPUlator의 Disassembly로 확인하면 돼요.

2단계: 나머지 포맷 하나씩

순서는 I → S → U → B → J가 좋아요. B와 J는 즉시값 비트가 흩어져 있어서 가장 까다로우니 뒤에 두세요.
포맷을 하나 끝낼 때마다 테스트를 한두 개 만드세요. 틀리면 바로 알 수 있어서 나중에 디버깅 시간이 크게 줄어요.

3단계: 파일 입력과 라벨 (two-pass)

줄 파싱: 주석 제거, 라벨 분리, 명령과 피연산자 분리
1패스에서는 라벨 주소만 기록하고, 2패스에서 인코딩하세요. 분기가 뒤에 있는 라벨을 가리킬 수 있어서 두 번 읽어야 해요.

4단계: 가상 명령과 지시어

쉬운 것(mv, nop, j, ret, beqz)부터 하세요.
li/la(+0x800 보정)와 .data/.bss 배치는 마지막에 하세요.

5단계: 출력과 검증

.bin 쓰기와 리스팅, 그리고 CPUlator 비교는 마지막이에요.
오류 처리(범위 초과, 미정의 라벨)는 각 단계에서 조금씩 붙이세요.

팁

처음 목표는 PDF 21쪽의 스위치→LED 예제가 오류 없이 어셈블되는 거예요. 이게 되면 뼈대는 완성이에요.
막히면 증상을 알려 주세요. 정답 코드 대신 어디를 봐야 하는지 힌트를 드릴게요.

1단계부터 시작해 볼까요? 만든 코드를 붙여 주시면 리뷰해 드릴게요.|
|2|include <iostream>
#include <string>

unsigned int encodeR(
    string op,
    int rd,
    int rs1,
    int rs2
) {
    unsigned int opcode = 0x33;
    unsigned int funct3 = 0;
    unsigned int funct7 = 0;

    if (op == "add") {
        funct3 = 0b000;
        funct7 = 0b0000000;
    }
    else if (op == "sub") {
        funct3 = 0b000;
        funct7 = 0b0100000;
    }

    unsigned int instruction =
        (funct7 << 25) |
        (rs2 << 20) |
        (rs1 << 15) |
        (funct3 << 12) |
        (rd << 7) |
        opcode;

    return instruction;
}

int main() {
    unsigned int result = encodeR("add", 5, 10, 11);

    cout << hex << result << endl;
} 이거 어떰|비트 조립은 정확해요. add t0, a0, a1(rd=5, rs1=10, rs2=11)이면 0x00B502B3이 나와야 하고, 이 코드의 계산이 그 값과 맞아요. 1단계 목표는 이미 달성했어요.

고쳐야 할 것

컴파일이 안 돼요. string, cout, hex, endl은 std::가 필요해요. using namespace std;를 쓰거나 std::string처럼 붙이세요.
모르는 명령이 조용히 add로 인코딩돼요. encodeR("foo", ...)을 호출해도 funct3, funct7이 0으로 남아서 add 결과가 나와요. 이 과제는 "알 수 없는 명령은 오류"가 요구사항이라, 지금 버릇을 잡아 두면 좋아요. 예외를 던지거나 실패를 알리는 방법을 하나 정하세요.
출력 형식이 불편해요. hex만 쓰면 b502b3처럼 앞의 0이 빠지고 소문자로 나와요. <iomanip>의 setw(8), setfill('0'), uppercase를 쓰면 00B502B3으로 PDF 리스팅과 같은 모양이 돼요. 나중에 .lst를 만들 때도 쓰게 돼요.
사소한 건 string op를 const string&로 받는 것 정도예요.

다음 단계 방향

if / else if 사슬은 R-type이 18개(M 확장 포함)라 금방 길어져요. op → (funct7, funct3) 표로 바꾸는 걸 생각해 보세요. C++이면 std::map이나 unordered_map이 맞아요. 이렇게 하면 "표에 없음 = 오류"도 자연스럽게 해결돼요.
지금은 encodeR(..., 5, 10, 11)처럼 번호를 직접 넘기고 있어요. 다음은 "t0", "a0" 같은 이름을 번호로 바꾸는 표와 함수예요. 잘못된 이름(x32, q9)이면 오류를 내야 하는 곳이기도 해요.
그다음에 "add t0, a0, a1" 문자열 한 줄을 쪼개서 위 함수들을 부르는 걸 해 보세요. 쉼표와 공백 처리가 처음엔 꽤 헷갈려요.|

### 검증 프롬프트 (결과를 AI에게 보여 주고 확인을 요청한 것)

| 단계 | AI에게 보여 준 것 | 요청과 결과 |
|---|---|---|
| 스토어 명령 실패 | `FAIL 예외: 지원하지 않는 명령: 'sw'` 테스트 출력과 코드 | 원인 문의 → 스토어 처리 블록이 `throw` 뒤에 있어 실행되지 않음, 위치 수정 |
| 예제 1 실행 | 실행 화면 영상 | 어떤지 문의 → Disassembly 기계어와 동작(시간 증가, KEY0 시작/정지) 확인 |
| 전체 동작 여부 | "지금 우리가 만든 어셈블리어가 제대로 작동이 되고 있는 거지?" | 확인된 것(예제 1)과 아직 확인 안 된 것(예제 2~4)을 구분해서 안내받음 |
| 예제 전환 오동작 | 예제 1 실행 후 예제 2가 한 번 멈췄다 다시 시작해야 실행됨 | 원인 문의 → 이전 예제의 CPU/타이머/인터럽트 상태가 남는 것으로 보임, 예제마다 새로고침해서 로드 |
| 최종 검증 | `.lst` 4개와 예제 1~4 CPUlator 스크린샷 4장 | `.lst`와 Disassembly 대조 요청 → 91개 중 86개 일치, 나머지 5개는 예제 3의 변수 영역(실행 중 값이 바뀜)이라 정상 |


