#include <iostream>
#include <iomanip>
#include <string>
#include <vector>
#include <stdexcept>
#include <cstdlib>
#include <map>
#include <set>
#include <fstream>
#include <algorithm>

using namespace std;

const unsigned int TEXT_START = 0x00010000;               // 이미지가 로드되는 주소
const unsigned int STACK_TOP  = 0x00040000;               // _stack_top
typedef map<string, long long> LabelTable;                // 이름 -> 값 (라벨 주소, .equ 상수)

// ---------- 1) 레지스터 이름 -> 번호 ----------
int regNum(const string& name) {
    static const char* abi[32] = {
        "zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1",
        "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7",
        "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11",
        "t3", "t4", "t5", "t6"
    };
    for (int i = 0; i < 32; i++)
        if (name == abi[i]) return i;
    if (name == "fp") return 8;

    if (name.size() >= 2 && name.size() <= 3 && name[0] == 'x') {
        bool allDigits = true;
        for (size_t i = 1; i < name.size(); i++)
            if (name[i] < '0' || name[i] > '9') allDigits = false;
        bool leadingZero = (name.size() == 3 && name[1] == '0');
        if (allDigits && !leadingZero) {
            int n = stoi(name.substr(1));
            if (n <= 31) return n;
        }
    }
    throw runtime_error("잘못된 레지스터: '" + name + "'");
}

// ---------- 2) 문자열 도구 ----------
string trim(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// '#' 부터 주석.  단, "..." 문자열이나 '...' 문자 상수 안의 # 은 주석이 아님
string stripComment(const string& s) {
    bool inStr = false, inChr = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if ((inStr || inChr) && c == '\\') { i++; continue; }      // \" 같은 이스케이프 건너뜀
        if (c == '"' && !inChr) inStr = !inStr;
        else if (c == '\'' && !inStr) inChr = !inChr;
        else if (c == '#' && !inStr && !inChr) return s.substr(0, i);
    }
    return s;
}

// 쉼표로 분리.  따옴표 안의 쉼표는 구분자가 아님:  .asciz "a, b"
vector<string> splitOperands(const string& s) {
    vector<string> out;
    if (trim(s).empty()) return out;
    string cur;
    bool inStr = false, inChr = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if ((inStr || inChr) && c == '\\' && i + 1 < s.size()) {
            cur += c; cur += s[++i]; continue;
        }
        if (c == '"' && !inChr) inStr = !inStr;
        else if (c == '\'' && !inStr) inChr = !inChr;
        if (c == ',' && !inStr && !inChr) { out.push_back(trim(cur)); cur.clear(); continue; }
        cur += c;
    }
    out.push_back(trim(cur));
    return out;
}

// ---------- 수식 계산기 ----------
// 숫자(10진/0x/0b), 문자 'A', 심볼(.equ, 라벨), 연산자  + - * / % << >> & | ^ ~ ( )
//   예)  (1 << IRQ_TIMER) | (1 << IRQ_KEY)     SCREEN_H * 512 / 4     -'a' + 10
// 우선순위는 C 와 같다:  |  <  ^  <  &  <  << >>  <  + -  <  * / %  <  단항(- + ~)
struct Expr {
    string s; size_t i; const LabelTable* syms;
    Expr(const string& str, const LabelTable* t) : s(str), i(0), syms(t) {}

    void skip() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++; }
    // 다음 글자들이 op 와 같으면 소비하고 true
    bool eat(const string& op) {
        skip();
        if (s.compare(i, op.size(), op) == 0) {
            // '<' 하나만 쓴 경우를 '<<' 로 오인하지 않게 (여기서는 << >> 만 지원)
            i += op.size();
            return true;
        }
        return false;
    }

    long long orExpr() {
        long long v = xorExpr();
        while (eat("|")) v |= xorExpr();
        return v;
    }
    long long xorExpr() {
        long long v = andExpr();
        while (eat("^")) v ^= andExpr();
        return v;
    }
    long long andExpr() {
        long long v = shiftExpr();
        while (eat("&")) v &= shiftExpr();
        return v;
    }
    long long shiftExpr() {
        long long v = addExpr();
        for (;;) {
            if (eat("<<")) { long long n = addExpr(); checkShift(n); v <<= n; }
            else if (eat(">>")) { long long n = addExpr(); checkShift(n); v >>= n; }
            else return v;
        }
    }
    static void checkShift(long long n) {
        if (n < 0 || n > 62) throw runtime_error("시프트 양 오류: " + to_string(n));
    }
    long long addExpr() {
        long long v = mulExpr();
        for (;;) {
            if (eat("+")) v += mulExpr();
            else if (eat("-")) v -= mulExpr();
            else return v;
        }
    }
    long long mulExpr() {
        long long v = unary();
        for (;;) {
            if (eat("*")) v *= unary();
            else if (eat("/")) { long long d = unary(); if (!d) throw runtime_error("0으로 나눔"); v /= d; }
            else if (eat("%")) { long long d = unary(); if (!d) throw runtime_error("0으로 나눔"); v %= d; }
            else return v;
        }
    }
    long long unary() {
        if (eat("-")) return -unary();
        if (eat("+")) return unary();
        if (eat("~")) return ~unary();
        return primary();
    }
    long long primary() {
        skip();
        if (i >= s.size()) throw runtime_error("식이 불완전함: '" + s + "'");
        char c = s[i];

        if (c == '(') {
            i++;
            long long v = orExpr();
            if (!eat(")")) throw runtime_error("닫는 괄호가 없음: '" + s + "'");
            return v;
        }
        if (c == '\'') {                                       // 문자 상수 'A', '\n'
            if (i + 2 < s.size() && s[i + 1] != '\\' && s[i + 2] == '\'') {
                long long v = (unsigned char)s[i + 1]; i += 3; return v;
            }
            if (i + 3 < s.size() && s[i + 1] == '\\' && s[i + 3] == '\'') {
                long long v;
                switch (s[i + 2]) {
                    case 'n': v = '\n'; break;  case 't': v = '\t'; break;  case 'r': v = '\r'; break;
                    case '0': v = 0; break;     case '\\': v = '\\'; break; case '\'': v = '\''; break;
                    case '"': v = '"'; break;
                    default: throw runtime_error("알 수 없는 문자 이스케이프: '" + s + "'");
                }
                i += 4; return v;
            }
            throw runtime_error("잘못된 문자 상수: '" + s + "'");
        }
        if (isdigit((unsigned char)c)) {                       // 숫자
            size_t j = i;
            while (j < s.size() && isalnum((unsigned char)s[j])) j++;
            string tok = s.substr(i, j - i);
            i = j;
            int base = 10; size_t k = 0;
            if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) { base = 16; k = 2; }
            else if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'b' || tok[1] == 'B')) { base = 2; k = 2; }
            char* end = nullptr;
            long long v = strtoll(tok.c_str() + k, &end, base);
            if (*end != '\0') throw runtime_error("잘못된 숫자: '" + tok + "'");
            return v;
        }
        if (isalpha((unsigned char)c) || c == '_' || c == '.' || c == '$') {   // 심볼
            size_t j = i;
            while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '.' || s[j] == '$')) j++;
            string name = s.substr(i, j - i);
            i = j;
            if (name == "_stack_top") return STACK_TOP;
            if (name == "TEXT_START") return TEXT_START;
            if (syms) {
                auto it = syms->find(name);
                if (it != syms->end()) return it->second;
            }
            throw runtime_error("미정의 심볼: '" + name + "'");
        }
        throw runtime_error(string("식에 쓸 수 없는 문자 '") + c + "': '" + s + "'");
    }
};

long long evalExpr(const string& str, const LabelTable* syms) {
    if (trim(str).empty()) throw runtime_error("값이 비어 있음");
    Expr e(str, syms);
    long long v = e.orExpr();
    e.skip();
    if (e.i != e.s.size()) throw runtime_error("식 끝에 알 수 없는 글자: '" + str + "'");
    return v;
}

// 지금 쓰는 심볼 표.  Pass 2 에서 인코더들이 즉시값 안의 .equ / 라벨 이름을 찾을 때 쓴다.
const LabelTable* gSyms = nullptr;

// 즉시값 하나를 숫자로 (수식, .equ 이름 허용)
long long parseImm(const string& s) { return evalExpr(s, gSyms); }

long long parseImm12(const string& s) {
    long long v = parseImm(s);
    if (v < -2048 || v > 2047)
        throw runtime_error("즉시값 범위 초과 (-2048~2047): " + to_string(v));
    return v;
}

// "12(sp)", "(a0)", "-4(s0)" -> imm, rs1
void parseMem(const string& s0, long long& imm, int& rs1) {
    string s = trim(s0);
    size_t l = s.rfind('(');                  // 맨 뒤 괄호 = 레지스터   예: (4*2)(sp)
    size_t r = s.rfind(')');
    if (l == string::npos || r == string::npos || r < l || r != s.size() - 1)
        throw runtime_error("메모리 피연산자는 imm(rs1) 형식이어야 함: '" + s0 + "'");
    string immStr = trim(s.substr(0, l));
    imm = immStr.empty() ? 0 : parseImm12(immStr);
    rs1 = regNum(trim(s.substr(l + 1, r - l - 1)));
}

// ---------- 3) 인코더 ----------
unsigned int encodeR(const string& op, int rd, int rs1, int rs2) {
    const unsigned int opcode = 0x33;
    unsigned int funct3, funct7;

    if      (op == "add")    { funct7 = 0b0000000; funct3 = 0b000; }
    else if (op == "sub")    { funct7 = 0b0100000; funct3 = 0b000; }
    else if (op == "sll")    { funct7 = 0b0000000; funct3 = 0b001; }
    else if (op == "slt")    { funct7 = 0b0000000; funct3 = 0b010; }
    else if (op == "sltu")   { funct7 = 0b0000000; funct3 = 0b011; }
    else if (op == "xor")    { funct7 = 0b0000000; funct3 = 0b100; }
    else if (op == "srl")    { funct7 = 0b0000000; funct3 = 0b101; }
    else if (op == "sra")    { funct7 = 0b0100000; funct3 = 0b101; }
    else if (op == "or")     { funct7 = 0b0000000; funct3 = 0b110; }
    else if (op == "and")    { funct7 = 0b0000000; funct3 = 0b111; }
    else if (op == "mul")    { funct7 = 0b0000001; funct3 = 0b000; }
    else if (op == "mulh")   { funct7 = 0b0000001; funct3 = 0b001; }
    else if (op == "mulhsu") { funct7 = 0b0000001; funct3 = 0b010; }
    else if (op == "mulhu")  { funct7 = 0b0000001; funct3 = 0b011; }
    else if (op == "div")    { funct7 = 0b0000001; funct3 = 0b100; }
    else if (op == "divu")   { funct7 = 0b0000001; funct3 = 0b101; }
    else if (op == "rem")    { funct7 = 0b0000001; funct3 = 0b110; }
    else if (op == "remu")   { funct7 = 0b0000001; funct3 = 0b111; }
    else throw runtime_error("지원하지 않는 명령: '" + op + "'");

    return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) |
           (funct3 << 12) | (rd << 7) | opcode;
}

// I-type 공통 조립: imm[11:0] | rs1 | funct3 | rd | opcode
unsigned int encodeI(long long imm, int rs1, unsigned int funct3, int rd, unsigned int opcode) {
    return (((unsigned int)imm & 0xFFF) << 20) | (rs1 << 15) |
           (funct3 << 12) | (rd << 7) | opcode;
}

// S-type 조립: imm[11:5] | rs2 | rs1 | funct3 | imm[4:0] | opcode
unsigned int encodeS(long long imm, int rs2, int rs1, unsigned int funct3) {
    unsigned int u = (unsigned int)imm & 0xFFF;       // 12비트로 자르기
    unsigned int immHi = (u >> 5) & 0x7F;             // imm[11:5] -> bit 31..25
    unsigned int immLo = u & 0x1F;                    // imm[4:0]  -> bit 11..7
    return (immHi << 25) | (rs2 << 20) | (rs1 << 15) |
           (funct3 << 12) | (immLo << 7) | 0x23;
}

// 스토어 (opcode 0x23)
int storeFunct3(const string& op) {
    if (op == "sb") return 0b000;
    if (op == "sh") return 0b001;
    if (op == "sw") return 0b010;
    return -1;
}

// U-type 조립: imm[31:12] | rd | opcode   (imm 은 20비트 값 그대로)
unsigned int encodeU(long long imm20, int rd, unsigned int opcode) {
    return (((unsigned int)imm20 & 0xFFFFF) << 12) | (rd << 7) | opcode;
}

// B-type 조립: imm[12|10:5] | rs2 | rs1 | funct3 | imm[4:1|11] | opcode
unsigned int encodeB(long long off, int rs2, int rs1, unsigned int funct3) {
    unsigned int u = (unsigned int)off & 0x1FFF;      // 13비트 (최하위 비트는 항상 0)
    return (((u >> 12) & 1) << 31) | (((u >> 5) & 0x3F) << 25) |
           (rs2 << 20) | (rs1 << 15) | (funct3 << 12) |
           (((u >> 1) & 0xF) << 8) | (((u >> 11) & 1) << 7) | 0x63;
}

// J-type 조립: imm[20|10:1|11|19:12] | rd | opcode
unsigned int encodeJ(long long off, int rd) {
    unsigned int u = (unsigned int)off & 0x1FFFFF;    // 21비트
    return (((u >> 20) & 1) << 31) | (((u >> 1) & 0x3FF) << 21) |
           (((u >> 11) & 1) << 20) | (((u >> 12) & 0xFF) << 12) |
           (rd << 7) | 0x6F;
}

// 분기 (opcode 0x63)
int branchFunct3(const string& op) {
    if (op == "beq")  return 0b000;
    if (op == "bne")  return 0b001;
    if (op == "blt")  return 0b100;
    if (op == "bge")  return 0b101;
    if (op == "bltu") return 0b110;
    if (op == "bgeu") return 0b111;
    return -1;
}


// 분기/점프 대상 -> PC 기준 오프셋.  limit: 분기 4096, jal 1048576
//   "+8", "-4"  : 그대로 PC 상대 오프셋
//   "loop"      : 라벨 주소 - 이 명령의 PC
long long targetOffset(const string& t0, unsigned int pc, const LabelTable* labels, long long limit) {
    string t = trim(t0);
    long long off;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
        off = parseImm(t);
    } else {
        if (!labels) throw runtime_error("라벨을 쓸 수 없음 (한 줄 모드): '" + t + "'");
        auto it = labels->find(t);
        if (it == labels->end()) throw runtime_error("미정의 라벨: '" + t + "'");
        off = (long long)it->second - (long long)pc;
    }
    if (off % 2 != 0)
        throw runtime_error("오프셋이 홀수: " + to_string(off));
    if (off < -limit || off > limit - 2)
        throw runtime_error("분기/점프 거리 초과 (" + to_string(off) + ")");
    return off;
}

// CSR 이름 -> 번호.  이름이 아니면 숫자(0x300 등)로 읽는다
int csrNum(const string& s0) {
    string s = trim(s0);
    static const struct { const char* name; int num; } table[] = {
        {"mstatus", 0x300}, {"mie", 0x304},   {"mtvec", 0x305},
        {"mscratch", 0x340}, {"mepc", 0x341}, {"mcause", 0x342},
        {"mtval", 0x343},   {"mip", 0x344},   {"mhartid", 0xF14},
    };
    for (auto& e : table)
        if (s == e.name) return e.num;
    long long v = parseImm(s);
    if (v < 0 || v > 0xFFF)
        throw runtime_error("CSR 번호 범위 초과 (0~0xFFF): " + to_string(v));
    return (int)v;
}

// ---------- 4) 명령 종류 판별 ----------
bool isROp(const string& op) {
    static const char* names[] = {"add","sub","sll","slt","sltu","xor","srl","sra","or","and",
                                  "mul","mulh","mulhsu","mulhu","div","divu","rem","remu"};
    for (auto n : names) if (op == n) return true;
    return false;
}

// 즉시값 연산 (opcode 0x13) : funct3 반환, 아니면 -1
int aluImmFunct3(const string& op) {
    if (op == "addi")  return 0b000;
    if (op == "slti")  return 0b010;
    if (op == "sltiu") return 0b011;
    if (op == "xori")  return 0b100;
    if (op == "ori")   return 0b110;
    if (op == "andi")  return 0b111;
    return -1;
}

// 로드 (opcode 0x03)
int loadFunct3(const string& op) {
    if (op == "lb")  return 0b000;
    if (op == "lh")  return 0b001;
    if (op == "lw")  return 0b010;
    if (op == "lbu") return 0b100;
    if (op == "lhu") return 0b101;
    return -1;
}

// ---------- 4-2) 가상 명령 -> 진짜 명령으로 치환 ----------
// op / ops 를 제자리에서 바꾼다.  가상 명령이 아니면 아무것도 안 함.
void expandPseudo(string& op, vector<string>& ops) {
    auto need = [&](size_t n) {
        if (ops.size() != n)
            throw runtime_error("'" + op + "' 는 피연산자 " + to_string(n) +
                                "개 필요 (현재 " + to_string(ops.size()) + "개)");
    };

    if (op == "nop")        { need(0); op = "addi"; ops = {"x0", "x0", "0"}; }
    else if (op == "mv")    { need(2); op = "addi"; ops = {ops[0], ops[1], "0"}; }
    else if (op == "not")   { need(2); op = "xori"; ops = {ops[0], ops[1], "-1"}; }
    else if (op == "neg")   { need(2); op = "sub";  ops = {ops[0], "x0", ops[1]}; }
    else if (op == "jr")    { need(1); op = "jalr"; ops = {"x0", "0(" + ops[0] + ")"}; }
    else if (op == "ret")   { need(0); op = "jalr"; ops = {"x0", "0(ra)"}; }
    else if (op == "call")  { need(1); op = "jal";  ops = {"ra", ops[0]}; }
    else if (op == "jal" && ops.size() == 1) { ops = {"ra", ops[0]}; }   // jal label

    // 분기 가상 명령
    else if (op == "beqz")  { need(2); op = "beq"; ops = {ops[0], "x0", ops[1]}; }
    else if (op == "bnez")  { need(2); op = "bne"; ops = {ops[0], "x0", ops[1]}; }
    else if (op == "bgt")   { need(3); op = "blt";  ops = {ops[1], ops[0], ops[2]}; }   // 피연산자 순서 교환
    else if (op == "ble")   { need(3); op = "bge";  ops = {ops[1], ops[0], ops[2]}; }
    else if (op == "bgtu")  { need(3); op = "bltu"; ops = {ops[1], ops[0], ops[2]}; }
    else if (op == "bleu")  { need(3); op = "bgeu"; ops = {ops[1], ops[0], ops[2]}; }

    else if (op == "bgez")  { need(2); op = "bge"; ops = {ops[0], "x0", ops[1]}; }
    else if (op == "bltz")  { need(2); op = "blt"; ops = {ops[0], "x0", ops[1]}; }
    else if (op == "blez")  { need(2); op = "bge"; ops = {"x0", ops[0], ops[1]}; }
    else if (op == "bgtz")  { need(2); op = "blt"; ops = {"x0", ops[0], ops[1]}; }

    // 비교 / 점프 가상 명령
    else if (op == "seqz")  { need(2); op = "sltiu"; ops = {ops[0], ops[1], "1"}; }
    else if (op == "snez")  { need(2); op = "sltu";  ops = {ops[0], "x0", ops[1]}; }
    else if (op == "sltz")  { need(2); op = "slt";   ops = {ops[0], ops[1], "x0"}; }
    else if (op == "sgtz")  { need(2); op = "slt";   ops = {ops[0], "x0", ops[1]}; }
    else if (op == "tail")  { need(1); op = "jal";   ops = {"x0", ops[0]}; }

    // CSR 가상 명령
    else if (op == "csrs")  { need(2); op = "csrrs";  ops = {"x0", ops[0], ops[1]}; }
    else if (op == "csrc")  { need(2); op = "csrrc";  ops = {"x0", ops[0], ops[1]}; }
    else if (op == "csrwi") { need(2); op = "csrrwi"; ops = {"x0", ops[0], ops[1]}; }
    else if (op == "csrr")  { need(2); op = "csrrs";  ops = {ops[0], ops[1], "x0"}; }
    else if (op == "csrw")  { need(2); op = "csrrw";  ops = {"x0", ops[0], ops[1]}; }
    else if (op == "csrsi") { need(2); op = "csrrsi"; ops = {"x0", ops[0], ops[1]}; }
    else if (op == "csrci") { need(2); op = "csrrci"; ops = {"x0", ops[0], ops[1]}; }
}

// ---------- 5) 한 줄 어셈블 ----------
unsigned int assembleLine(const string& rawLine, unsigned int pc = 0, const LabelTable* labels = nullptr) {
    string line = trim(stripComment(rawLine));
    if (line.empty()) throw runtime_error("빈 줄");

    size_t sp = line.find_first_of(" \t");
    string op   = (sp == string::npos) ? line : line.substr(0, sp);
    string rest = (sp == string::npos) ? ""   : line.substr(sp + 1);
    vector<string> ops = splitOperands(rest);

    expandPseudo(op, ops);          // 가상 명령이면 진짜 명령으로 바꿔 둔다

    auto need = [&](size_t n) {
        if (ops.size() != n)
            throw runtime_error("'" + op + "' 는 피연산자 " + to_string(n) +
                                "개 필요 (현재 " + to_string(ops.size()) + "개)");
    };

    // R-type: op rd, rs1, rs2
    if (isROp(op)) {
        need(3);
        return encodeR(op, regNum(ops[0]), regNum(ops[1]), regNum(ops[2]));
    }

    // I-type 즉시값 연산: op rd, rs1, imm
    int f3 = aluImmFunct3(op);
    if (f3 >= 0) {
        need(3);
        return encodeI(parseImm12(ops[2]), regNum(ops[1]), f3, regNum(ops[0]), 0x13);
    }

    // 시프트: op rd, rs1, shamt   (srai 만 imm[11:5] = 0100000)
    if (op == "slli" || op == "srli" || op == "srai") {
        need(3);
        long long shamt = parseImm(ops[2]);
        if (shamt < 0 || shamt > 31)
            throw runtime_error("shamt 범위 초과 (0~31): " + to_string(shamt));
        unsigned int funct3 = (op == "slli") ? 0b001 : 0b101;
        unsigned int funct7 = (op == "srai") ? 0b0100000 : 0;
        return encodeI((funct7 << 5) | shamt, regNum(ops[1]), funct3, regNum(ops[0]), 0x13);
    }

    // 로드: op rd, imm(rs1)
    f3 = loadFunct3(op);
    if (f3 >= 0) {
        need(2);
        long long imm; int rs1;
        parseMem(ops[1], imm, rs1);
        return encodeI(imm, rs1, f3, regNum(ops[0]), 0x03);
    }

    // 스토어: op rs2, imm(rs1)   (rd 가 없고 imm 이 두 조각)
    f3 = storeFunct3(op);
    if (f3 >= 0) {
        need(2);
        long long imm; int rs1;
        parseMem(ops[1], imm, rs1);
        return encodeS(imm, regNum(ops[0]), rs1, f3);
    }

    // U-type: lui / auipc rd, imm20
    if (op == "lui" || op == "auipc") {
        need(2);
        long long imm = parseImm(ops[1]);
        if (imm < -524288 || imm > 1048575)
            throw runtime_error("20비트 즉시값 범위 초과 (0~0xFFFFF): " + to_string(imm));
        return encodeU(imm, regNum(ops[0]), op == "lui" ? 0x37 : 0x17);
    }

    // B-type 분기: op rs1, rs2, label
    f3 = branchFunct3(op);
    if (f3 >= 0) {
        need(3);
        long long off = targetOffset(ops[2], pc, labels, 4096);
        return encodeB(off, regNum(ops[1]), regNum(ops[0]), f3);
    }

    // J-type: jal rd, label   /   j label (= jal x0, label)
    if (op == "jal") {
        need(2);
        return encodeJ(targetOffset(ops[1], pc, labels, 1048576), regNum(ops[0]));
    }
    if (op == "j") {
        need(1);
        return encodeJ(targetOffset(ops[0], pc, labels, 1048576), 0);
    }

    // jalr rd, imm(rs1)
    if (op == "jalr") {
        need(2);
        long long imm; int rs1;
        parseMem(ops[1], imm, rs1);
        return encodeI(imm, rs1, 0b000, regNum(ops[0]), 0x67);
    }

    // 고정 인코딩 시스템 명령 (피연산자 없음)
    if (op == "ecall" || op == "ebreak" || op == "fence" || op == "mret" || op == "wfi") {
        need(0);
        if (op == "ecall")  return 0x00000073;
        if (op == "ebreak") return 0x00100073;
        if (op == "fence")  return 0x0FF0000F;
        if (op == "mret")   return 0x30200073;
        return 0x10500073;                       // wfi
    }

    // CSR: op rd, csr, rs1  (csrrw/csrrs/csrrc)   op rd, csr, uimm5  (csrrwi/csrrsi/csrrci)
    int csrF3 = -1;
    if      (op == "csrrw")  csrF3 = 0b001;
    else if (op == "csrrs")  csrF3 = 0b010;
    else if (op == "csrrc")  csrF3 = 0b011;
    else if (op == "csrrwi") csrF3 = 0b101;
    else if (op == "csrrsi") csrF3 = 0b110;
    else if (op == "csrrci") csrF3 = 0b111;
    if (csrF3 >= 0) {
        need(3);
        int rd  = regNum(ops[0]);
        int csr = csrNum(ops[1]);
        int rs1;                                  // 레지스터 번호 또는 5비트 상수
        if (csrF3 >= 0b101) {
            long long u = parseImm(ops[2]);
            if (u < 0 || u > 31)
                throw runtime_error("5비트 상수 범위 초과 (0~31): " + to_string(u));
            rs1 = (int)u;
        } else {
            rs1 = regNum(ops[2]);
        }
        return encodeI(csr, rs1, csrF3, rd, 0x73);
    }

    throw runtime_error("지원하지 않는 명령: '" + op + "'");
}

// ---------- 6) 영역 / 상수 / 문자열 도구 ----------
const int TEXT = 0, DATA = 1, BSS = 2;                   // 영역 번호

// 한 줄(본문) -> 명령(또는 지시어) 이름과 피연산자
void splitInst(const string& body, string& op, vector<string>& ops) {
    string line = trim(stripComment(body));
    size_t sp = line.find_first_of(" \t");
    op = (sp == string::npos) ? line : line.substr(0, sp);
    ops = splitOperands((sp == string::npos) ? "" : line.substr(sp + 1));
}

// 지금 시점에 값을 알 수 있는 식인가?  (숫자, 미리 정의된 상수, 앞에서 정의한 .equ, 그 수식)
bool tryConstant(const string& s0, long long& v, const LabelTable* syms = nullptr) {
    try { v = evalExpr(s0, syms); return true; }
    catch (const exception&) { return false; }
}

// "hi\n" 같은 문자열 리터럴 -> 실제 바이트들 (\n \t \0 \\ \" 지원)
string parseString(const string& tok0) {
    string t = trim(tok0);
    if (t.size() < 2 || t.front() != '"' || t.back() != '"')
        throw runtime_error("문자열은 \"...\" 형식이어야 함: '" + tok0 + "'");
    string out;
    for (size_t i = 1; i + 1 < t.size(); i++) {
        char c = t[i];
        if (c != '\\') { out += c; continue; }
        i++;
        if (i + 1 >= t.size()) throw runtime_error("문자열 끝의 잘못된 이스케이프");
        switch (t[i]) {
            case 'n':  out += '\n'; break;
            case 't':  out += '\t'; break;
            case 'r':  out += '\r'; break;
            case 'b':  out += '\b'; break;
            case 'a':  out += '\a'; break;
            case '0':  out += '\0'; break;
            case '\\': out += '\\'; break;
            case '"':  out += '"';  break;
            case '\'': out += '\''; break;
            case 'x': {                                    // \xHH (16진 1~2자리)
                size_t j = i + 1; int val = 0, digits = 0;
                while (j + 1 < t.size() && digits < 2 && isxdigit((unsigned char)t[j])) {
                    val = val * 16 + (isdigit((unsigned char)t[j]) ? t[j] - '0' : (tolower(t[j]) - 'a' + 10));
                    j++; digits++;
                }
                if (digits == 0) throw runtime_error("잘못된 \\x 이스케이프");
                out += (char)val; i = j - 1;
                break;
            }
            default:   throw runtime_error(string("지원하지 않는 이스케이프 \\") + t[i]);
        }
    }
    return out;
}

bool isDirective(const string& op) { return !op.empty() && op[0] == '.'; }

// ---------- 7) li / la ----------
// Pass 1: 이 줄의 크기(바이트).  li 는 값에 따라 4 또는 8, la 는 항상 8
int instSize(const string& body, const LabelTable* syms = nullptr) {
    string op; vector<string> ops;
    splitInst(body, op, ops);
    if (op == "la") return 8;
    if (op == "li") {
        long long v;
        if (ops.size() == 2 && tryConstant(ops[1], v, syms)) {
            if (v > 0x7FFFFFFFLL && v <= 0xFFFFFFFFLL) v -= (1LL << 32);   // 0xFFFFFFFF -> -1 (Pass 2 와 같은 규칙)
            if (v >= -2048 && v <= 2047) return 4;
        }
        return 8;           // 큰 값, 또는 아직 값을 모르는 심볼(라벨 등)
    }
    return 4;
}

// Pass 2: 한 줄 -> 기계어 1~2개.  size 는 Pass 1 에서 정한 값(반드시 그대로 지킨다)
vector<unsigned int> assembleInst(const string& body, unsigned int pc,
                                  const LabelTable* labels, int size) {
    string op; vector<string> ops;
    splitInst(body, op, ops);

    if (op == "li") {
        if (ops.size() != 2)
            throw runtime_error("'li' 는 피연산자 2개 필요 (현재 " + to_string(ops.size()) + "개)");
        int rd = regNum(ops[0]);

        long long v = evalExpr(ops[1], labels);          // 틀리면 구체적인 오류 메시지가 그대로 나옴
        if (v < -(1LL << 31) || v > 0xFFFFFFFFLL)
            throw runtime_error("32비트 범위 초과: " + to_string(v));
        if (v > 0x7FFFFFFFLL) v -= (1LL << 32);          // 0xFFFFFFFF -> -1

        if (size == 4) {
            return { encodeI(v, 0, 0b000, rd, 0x13) };   // addi rd, x0, v
        }
        long long hi = (v + 0x800) >> 12;                // 하위 12비트가 음수로 읽히는 만큼 보정
        long long lo = v - (hi << 12);                   // -2048 ~ 2047
        return { encodeU(hi, rd, 0x37),                  // lui  rd, hi
                 encodeI(lo, rd, 0b000, rd, 0x13) };     // addi rd, rd, lo
    }

    if (op == "la") {
        if (ops.size() != 2)
            throw runtime_error("'la' 는 피연산자 2개 필요 (현재 " + to_string(ops.size()) + "개)");
        int rd = regNum(ops[0]);
        long long target = evalExpr(ops[1], labels);     // 라벨, 라벨+수식 모두 가능
        long long delta = target - (long long)pc;        // pc = auipc 명령의 주소
        long long hi = (delta + 0x800) >> 12;
        long long lo = delta - (hi << 12);
        return { encodeU(hi, rd, 0x17),                  // auipc rd, hi
                 encodeI(lo, rd, 0b000, rd, 0x13) };     // addi  rd, rd, lo
    }

    return { assembleLine(body, pc, labels) };           // 나머지는 명령 1개
}

// ---------- 8) 지시어 ----------
// Pass 1: 데이터 지시어가 차지하는 바이트 수
int directiveSize(const string& op, const vector<string>& ops, int sec,
                  unsigned int off, const LabelTable& syms) {
    bool isData = (op == ".byte" || op == ".half" || op == ".word" ||
                   op == ".ascii" || op == ".asciz");
    if (isData && sec == BSS)
        throw runtime_error(".bss 에는 " + op + " 를 쓸 수 없음 (.space 만 허용)");

    if (op == ".byte" || op == ".half" || op == ".word") {
        if (ops.empty()) throw runtime_error(op + " 에 값이 필요함");
        int w = (op == ".byte") ? 1 : (op == ".half") ? 2 : 4;
        return (int)ops.size() * w;
    }
    if (op == ".ascii" || op == ".asciz") {
        if (ops.empty()) throw runtime_error(op + " 에 문자열이 필요함");
        int total = 0;
        for (auto& o : ops) total += (int)parseString(o).size() + (op == ".asciz" ? 1 : 0);
        return total;
    }
    if (op == ".space") {
        if (ops.size() != 1) throw runtime_error(".space 는 피연산자 1개 필요");
        long long n;
        if (!tryConstant(ops[0], n, &syms))
            throw runtime_error(".space 크기는 숫자나 앞에서 정의한 .equ 상수여야 함");
        if (n < 0 || n > 0x100000) throw runtime_error(".space 크기 범위 오류: " + to_string(n));
        return (int)n;
    }
    if (op == ".align") {
        if (ops.size() != 1) throw runtime_error(".align 은 피연산자 1개 필요");
        long long k;
        if (!tryConstant(ops[0], k, &syms)) throw runtime_error(".align 값은 숫자여야 함");
        if (k < 0 || k > 12) throw runtime_error(".align 값 범위 오류 (0~12): " + to_string(k));
        unsigned int a = 1u << k;
        return (int)((a - off % a) % a);                 // 2^k 경계까지 채울 바이트 수
    }
    throw runtime_error("지원하지 않는 지시어: '" + op + "'");
}

void putLE(vector<unsigned char>& out, unsigned long long v, int width) {
    for (int i = 0; i < width; i++) out.push_back((unsigned char)((v >> (8 * i)) & 0xFF));
}

// Pass 2: 데이터 지시어 -> 실제 바이트 (리틀엔디안)
vector<unsigned char> directiveBytes(const string& op, const vector<string>& ops,
                                     int size, const LabelTable& syms) {
    vector<unsigned char> out;
    if (op == ".byte" || op == ".half" || op == ".word") {
        int w = (op == ".byte") ? 1 : (op == ".half") ? 2 : 4;
        long long lo = (w == 1) ? -128 : (w == 2) ? -32768 : -(1LL << 31);
        long long hi = (w == 1) ? 255  : (w == 2) ? 65535  : 0xFFFFFFFFLL;
        for (auto& o : ops) {
            long long v = evalExpr(o, &syms);            // 라벨/.equ 이름과 수식도 여기서 값이 됨
            if (v < lo || v > hi)
                throw runtime_error(op + " 값 범위 초과 (" + to_string(lo) + "~" +
                                    to_string(hi) + "): " + to_string(v));
            putLE(out, (unsigned long long)v, w);
        }
    } else if (op == ".ascii" || op == ".asciz") {
        for (auto& o : ops) {
            string str = parseString(o);
            for (char c : str) out.push_back((unsigned char)c);
            if (op == ".asciz") out.push_back(0);
        }
    } else {
        out.assign(size, 0);                             // .space, .align : 0 으로 채움
    }
    return out;
}

// ---------- 9) 여러 줄: two-pass ----------
struct Source {
    int no; string text; string label; string body;
    int sec; unsigned int off; int size;      // Pass 1 결과: 영역, 영역 안 오프셋, 크기
    bool bad;                                  // Pass 1 에서 오류가 난 줄 (Pass 2 에서 건너뜀)
    vector<unsigned char> bytes;               // Pass 2 결과
};

struct Program {
    vector<Source> src;
    vector<unsigned char> image[2];            // image[TEXT], image[DATA]   (bss 는 파일에 없음)
    unsigned int base[3];                      // 영역 시작 주소
    unsigned int bssEnd;
    LabelTable syms;                           // 라벨, .equ, 미리 정의 심볼
    map<string, pair<int, unsigned int> > labelPos;   // 라벨 -> (영역, 오프셋)
    set<string> globals;
};

bool isLabelName(const string& s) {
    if (s.empty() || (s[0] >= '0' && s[0] <= '9')) return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == '_' || c == '.')) return false;
    return true;
}

// 한 줄 -> 라벨 / 본문 분리 (주석 제거)
void splitLine(const string& raw, string& label, string& body) {
    string s = trim(stripComment(raw));
    label.clear();
    size_t c = s.find(':');
    if (c != string::npos && isLabelName(trim(s.substr(0, c)))) {
        label = trim(s.substr(0, c));
        s = trim(s.substr(c + 1));
    }
    body = s;
}

bool isReservedName(const string& n) {
    return n == "TEXT_START" || n == "_stack_top" || n == "_data_start" ||
           n == "_bss_start" || n == "_bss_end";
}

unsigned int align16(unsigned int x) { return (x + 15) & ~15u; }

// 성공하면 true.  오류는 errors 에 "줄번호: 메시지"
bool assembleProgram(const vector<string>& lines, Program& prog, vector<string>& errors) {
    prog = Program();
    LabelTable& syms = prog.syms;
    gSyms = &prog.syms;                         // 인코더 안의 즉시값 계산이 이 표를 쓴다               // Pass 1 동안에는 .equ 상수만 들어 있음
    unsigned int cnt[3] = {0, 0, 0};            // 영역별 위치 카운터
    int cur = TEXT;                             // 파일 첫 줄에 지시어가 없으면 .text 로 시작

    // ================= Pass 1: 크기 계산 + 라벨 위치 기록 =================
    for (size_t i = 0; i < lines.size(); i++) {
        Source s;
        s.no = (int)i + 1; s.text = lines[i]; s.bad = false;
        splitLine(lines[i], s.label, s.body);
        s.sec = cur; s.off = cnt[cur]; s.size = 0;

        try {
            if (!s.label.empty()) {
                if (isReservedName(s.label) || syms.count(s.label) || prog.labelPos.count(s.label))
                    throw runtime_error("중복 라벨/심볼 '" + s.label + "'");
                prog.labelPos[s.label] = make_pair(cur, cnt[cur]);
            }
            if (!s.body.empty()) {
                string op; vector<string> ops;
                splitInst(s.body, op, ops);

                if (op == ".text" || op == ".data" || op == ".bss") {
                    if (!ops.empty()) throw runtime_error(op + " 는 피연산자가 없음");
                    cur = (op == ".text") ? TEXT : (op == ".data") ? DATA : BSS;
                } else if (op == ".globl" || op == ".global") {
                    if (ops.size() != 1) throw runtime_error(op + " 는 심볼 하나 필요");
                    prog.globals.insert(ops[0]);
                } else if (op == ".equ") {
                    if (ops.size() != 2) throw runtime_error(".equ NAME, value 형식");
                    string name = ops[0];
                    if (!isLabelName(name)) throw runtime_error("잘못된 심볼 이름 '" + name + "'");
                    if (isReservedName(name) || syms.count(name) || prog.labelPos.count(name))
                        throw runtime_error("'" + name + "' 재정의 불가");
                    long long v;
                    if (!tryConstant(ops[1], v, &syms))
                        throw runtime_error(".equ 값은 숫자나 앞에서 정의한 상수여야 함: '" + ops[1] + "'");
                    syms[name] = v;
                } else if (isDirective(op)) {
                    s.size = directiveSize(op, ops, cur, cnt[cur], syms);
                } else {
                    if (cur == BSS) throw runtime_error(".bss 에는 명령을 둘 수 없음");
                    if (cnt[cur] % 4) throw runtime_error("명령이 4바이트 경계에 있지 않음 (.align 2 필요)");
                    s.size = instSize(s.body, &syms);
                }
            }
        } catch (const exception& e) {
            errors.push_back(to_string(s.no) + ": " + e.what());
            s.bad = true; s.size = 0;
        }
        cnt[s.sec] += s.size;                   // 영역을 바꾸는 줄은 size 0 이라 영향 없음
        prog.src.push_back(s);
    }

    // ================= 레이아웃 확정 =================
    unsigned int dataStart = TEXT_START + align16(cnt[TEXT]);     // text 끝을 16바이트로 올림
    unsigned int bssStart  = align16(dataStart + cnt[DATA]);      // data 끝을 16바이트로 올림
    prog.base[TEXT] = TEXT_START;
    prog.base[DATA] = dataStart;
    prog.base[BSS]  = bssStart;
    prog.bssEnd     = bssStart + cnt[BSS];
    if (prog.bssEnd > STACK_TOP)
        errors.push_back("0: 프로그램이 너무 큼 (_bss_end 가 _stack_top 을 넘음)");

    for (auto& kv : prog.labelPos)                                // 라벨 = 영역 시작 + 오프셋
        syms[kv.first] = prog.base[kv.second.first] + kv.second.second;
    syms["_data_start"] = dataStart;
    syms["_bss_start"]  = bssStart;
    syms["_bss_end"]    = prog.bssEnd;

    // ================= Pass 2: 인코딩 =================
    for (auto& s : prog.src) {
        if (s.body.empty() || s.bad) continue;
        string op; vector<string> ops;
        splitInst(s.body, op, ops);
        if (op == ".text" || op == ".data" || op == ".bss" || op == ".globl" ||
            op == ".global" || op == ".equ") continue;            // 주소/값만 정하는 지시어

        unsigned int addr = prog.base[s.sec] + s.off;
        try {
            if (isDirective(op)) {
                if (s.sec != BSS) s.bytes = directiveBytes(op, ops, s.size, syms);
            } else {
                vector<unsigned int> w = assembleInst(s.body, addr, &syms, s.size);
                if ((int)w.size() * 4 != s.size)
                    throw runtime_error("내부 오류: Pass 1 과 크기가 다름");
                for (unsigned int x : w) putLE(s.bytes, x, 4);
            }
        } catch (const exception& e) {
            errors.push_back(to_string(s.no) + ": " + e.what());
            if (s.sec != BSS) s.bytes.assign(s.size, 0);          // 주소가 어긋나지 않게 자리만 채움
        }
        if (s.sec != BSS) {
            vector<unsigned char>& img = prog.image[s.sec];
            if (img.size() != s.off) img.resize(s.off, 0);        // (안전장치)
            img.insert(img.end(), s.bytes.begin(), s.bytes.end());
        }
    }
    gSyms = nullptr;
    return errors.empty();
}

// .bin 에 들어갈 내용:  text ‖ 0 패딩 ‖ data   (bss 는 없음)
vector<unsigned char> makeImage(const Program& p) {
    vector<unsigned char> img = p.image[TEXT];
    if (!p.image[DATA].empty()) {
        img.resize(p.base[DATA] - TEXT_START, 0);                 // data 시작(16바이트 정렬)까지 패딩
        img.insert(img.end(), p.image[DATA].begin(), p.image[DATA].end());
    }
    return img;
}

// 명령어 기계어만 필요할 때 (테스트용): text 영역을 32비트 단위로
bool assembleProgram(const vector<string>& lines, vector<unsigned int>& words, vector<string>& errors) {
    Program p;
    bool ok = assembleProgram(lines, p, errors);
    const vector<unsigned char>& t = p.image[TEXT];
    for (size_t i = 0; i + 3 < t.size(); i += 4)
        words.push_back(t[i] | (t[i + 1] << 8) | (t[i + 2] << 16) | ((unsigned int)t[i + 3] << 24));
    return ok;
}

// 리스팅:  주소  기계어  소스   (+ 끝에 SYMBOLS)
void writeListing(const Program& p, ostream& out) {
    out << hex << uppercase << setfill('0');
    out << "; text  0x" << setw(8) << p.base[TEXT] << " ~ 0x" << setw(8) << p.base[TEXT] + p.image[TEXT].size()
        << dec << " (" << p.image[TEXT].size() << " bytes)\n" << hex;
    out << "; data  0x" << setw(8) << p.base[DATA] << " ~ 0x" << setw(8) << p.base[DATA] + p.image[DATA].size()
        << dec << " (" << p.image[DATA].size() << " bytes)\n" << hex;
    out << "; bss   0x" << setw(8) << p.base[BSS] << " ~ 0x" << setw(8) << p.bssEnd
        << dec << " (" << p.bssEnd - p.base[BSS] << " bytes, 파일에 없음)\n";
    out << "; bin 크기 " << makeImage(p).size() << " bytes\n\n" << hex;

    for (auto& s : p.src) {
        unsigned int addr = p.base[s.sec] + s.off;
        string op; vector<string> ops;
        splitInst(s.body, op, ops);
        if (s.bytes.empty()) {
            if (!s.body.empty() && s.sec == BSS && s.size > 0)
                out << setw(8) << addr << " (bss)    " << s.text << "\n";
            else
                out << "                  " << s.text << "\n";
            continue;
        }
        bool inst = !isDirective(op);
        size_t chunks = (s.bytes.size() + 3) / 4;
        for (size_t c = 0; c < chunks; c++) {
            if (chunks > 6 && c == 4) { out << "         ... (" << dec << chunks - 4 << hex << " chunks 생략)\n"; break; }
            out << setw(8) << addr + 4 * c << " ";
            size_t n = min<size_t>(4, s.bytes.size() - 4 * c);
            if (inst) {            // 명령어는 32비트 값으로
                unsigned int w = 0;
                for (size_t j = 0; j < n; j++) w |= (unsigned int)s.bytes[4 * c + j] << (8 * j);
                out << setw(8) << w;
            } else {               // 데이터는 메모리에 놓이는 바이트 순서 그대로
                for (size_t j = 0; j < n; j++) out << setw(2) << (unsigned int)s.bytes[4 * c + j];
            }
            if (c == 0) out << " " << s.text;
            out << "\n";
        }
    }

    // ---- 심볼 표: 이름, 주소, 영역(T/D/B 또는 = 상수), G 표시 ----
    out << "\nSYMBOLS\n";
    struct Row { unsigned int value; string name; char kind; };
    vector<Row> rows;
    for (auto& kv : p.syms) {
        Row r; r.name = kv.first; r.value = (unsigned int)(kv.second & 0xFFFFFFFFLL);
        auto it = p.labelPos.find(kv.first);
        if (it == p.labelPos.end()) r.kind = '=';                    // .equ 상수, 미리 정의된 심볼
        else r.kind = (it->second.first == TEXT) ? 'T' : (it->second.first == DATA) ? 'D' : 'B';
        rows.push_back(r);
    }
    for (auto name : {"TEXT_START", "_stack_top"}) {                 // 항상 상수라 표에 따로 없음
        Row r; r.name = name; r.kind = '=';
        r.value = (r.name == "TEXT_START") ? TEXT_START : STACK_TOP;
        rows.push_back(r);
    }
    sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.value != b.value ? a.value < b.value : a.name < b.name; });
    for (auto& r : rows) {
        out << left << setfill(' ') << setw(16) << r.name << right << setfill('0')
            << " " << setw(8) << r.value << " " << r.kind
            << (p.globals.count(r.name) ? " G" : "") << "\n";
    }
    out << dec << nouppercase << setfill(' ');
}

void printProgram(const vector<string>& lines) {
    Program p; vector<string> errors;
    if (!assembleProgram(lines, p, errors)) {
        for (auto& e : errors) cout << "오류 " << e << endl;
        return;
    }
    writeListing(p, cout);
}

// ---------- 테스트 ----------
void expectOk(const string& line, unsigned int expect) {
    try {
        unsigned int got = assembleLine(line);
        cout << (got == expect ? "OK   " : "FAIL ")
             << "0x" << hex << uppercase << setw(8) << setfill('0') << got
             << dec << nouppercase << setfill(' ') << "  " << line << endl;
    } catch (const exception& e) {
        cout << "FAIL 예외: " << e.what() << "  <- " << line << endl;
    }
}

void expectError(const string& line) {
    try {
        assembleLine(line);
        cout << "FAIL (오류가 나야 함)  " << line << endl;
    } catch (const exception& e) {
        cout << "OK   오류: " << e.what() << "  <- " << line << endl;
    }
}

void expectProgram(const string& name, const vector<string>& lines, const vector<unsigned int>& expect) {
    vector<unsigned int> words; vector<string> errors;
    bool ok = assembleProgram(lines, words, errors);
    bool same = ok && words == expect;
    cout << (same ? "OK   " : "FAIL ") << "프로그램: " << name << endl;
    if (!ok) for (auto& e : errors) cout << "       오류 " << e << endl;
}

void expectProgramError(const string& name, const vector<string>& lines) {
    vector<unsigned int> words; vector<string> errors;
    bool ok = assembleProgram(lines, words, errors);
    cout << (!ok ? "OK   " : "FAIL ") << "프로그램 오류: " << name;
    if (!errors.empty()) cout << "  -> " << errors[0];
    cout << endl;
}

// 영역별 바이트 검사 (sec: TEXT 또는 DATA)
void expectBytes(const string& name, const vector<string>& lines, int sec,
                 const vector<unsigned char>& expect) {
    Program p; vector<string> errors;
    bool ok = assembleProgram(lines, p, errors);
    cout << ((ok && p.image[sec] == expect) ? "OK   " : "FAIL ") << "영역 바이트: " << name << endl;
    for (auto& e : errors) cout << "       오류 " << e << endl;
}

void runTests() {
    // R-type (이전 단계)
    expectOk("add t0, a0, a1",       0x00B502B3);
    expectOk("sub t0, a0, a1",       0x40B502B3);
    expectOk("mul a0, a0, a1",       0x02B50533);

    // I-type 즉시값 연산
    expectOk("addi sp, sp, -16",     0xFF010113);
    expectOk("addi a0, a0, -2048",   0x80050513);
    expectOk("addi a0, a0, 2047",    0x7FF50513);
    expectOk("andi t0, a0, 0xFF",    0x0FF57293);
    expectOk("addi t0, zero, 'A'",   0x04100293);
    expectOk("addi t0, zero, 0b101", 0x00500293);

    // 시프트
    expectOk("slli t0, t0, 31",      0x01F29293);
    expectOk("srli t0, t0, 3",       0x0032D293);
    expectOk("srai t0, t0, 3",       0x4032D293);

    // 로드 / jalr
    expectOk("lw ra, 12(sp)",        0x00C12083);
    expectOk("lw t0, (a0)",          0x00052283);
    expectOk("lbu t0, 0(a0)",        0x00054283);
    expectOk("lw t0, -4(s0)",        0xFFC42283);
    expectOk("jalr x0, 0(ra)",       0x00008067);

    // S-type
    expectOk("sw t0, 8(sp)",         0x00512423);   // PDF 8쪽 예시
    expectOk("sw t2, 0(t1)",         0x00732023);   // PDF 19쪽 리스팅
    expectOk("sw t2, 0(t0)",         0x0072A023);   // PDF 19쪽 리스팅
    expectOk("sw t0, -4(sp)",        0xFE512E23);
    expectOk("sb t0, 0(a0)",         0x00550023);
    expectOk("sh a1, 2(a0)",         0x00B51123);
    expectOk("sw t0, (a0)",          0x00552023);

    // U-type
    expectOk("lui t0, 0xFF200",   0xFF2002B7);   // PDF 9쪽 (LEDR 주소 만들기)
    expectOk("lui sp, 0x40",      0x00040137);   // PDF 19쪽 (li sp,_stack_top 의 앞부분)
    expectOk("auipc t1, 0",       0x00000317);   // PDF 9쪽 / 19쪽
    expectOk("lui t0, 0x12346",   0x123462B7);   // PDF 12쪽 li 예제
    expectOk("auipc t0, 0x10",    0x00010297);
    expectOk("lui t0, 0xFFFFF",   0xFFFFF2B7);
    expectOk("lui a0, -1",        0xFFFFF537);

    // 시스템 / CSR
    expectOk("ecall",                 0x00000073);
    expectOk("ebreak",                0x00100073);
    expectOk("fence",                 0x0FF0000F);
    expectOk("mret",                  0x30200073);
    expectOk("wfi",                   0x10500073);
    expectOk("csrrw x0, mtvec, t0",   0x30529073);   // PDF 10쪽 (csrw mtvec, t0)
    expectOk("csrrsi x0, mstatus, 8", 0x30046073);   // PDF 10쪽 (csrsi mstatus, 8)
    expectOk("csrrci x0, mstatus, 8", 0x30047073);
    expectOk("csrrs t1, mhartid, x0", 0xF1402373);
    expectOk("csrrc a0, mie, a1",     0x3045B573);
    expectOk("csrrwi a0, mscratch, 5",0x3402D573);
    expectOk("csrrs t0, 0x300, x0",   0x300022F3);   // CSR 를 숫자로

    // 가상 명령 (진짜 명령으로 치환)
    expectOk("nop",                   0x00000013);
    expectOk("mv a0, a1",             0x00058513);
    expectOk("not a0, a1",            0xFFF5C513);
    expectOk("neg a0, a1",            0x40B00533);
    expectOk("ret",                   0x00008067);
    expectOk("jr t0",                 0x00028067);
    expectOk("beqz a0, +0",           0x00050063);
    expectOk("bnez a0, +0",           0x00051063);
    expectOk("bgt a0, a1, +0",        0x00A5C063);   // = blt a1, a0
    expectOk("ble a0, a1, +0",        0x00A5D063);   // = bge a1, a0
    expectOk("bgtu a0, a1, +0",       0x00A5E063);
    expectOk("bleu a0, a1, +0",       0x00A5F063);
    expectOk("csrr t0, mcause",       0x342022F3);
    expectOk("csrw mtvec, t0",        0x30529073);   // PDF 10쪽
    expectOk("csrsi mstatus, 8",      0x30046073);   // PDF 10쪽
    expectOk("csrci mstatus, 8",      0x30047073);

    expectProgram("call / ret / jal label", {
        "      call f",
        "      jal  f          # = jal ra, f",
        "f:    ret",
    }, {0x008000EF, 0x004000EF, 0x00008067});

    // B / J 를 숫자 오프셋으로 (한 줄 모드)
    expectOk("beq a0, a1, +8",    0x00B50463);   // PDF 8쪽 예시
    expectOk("j -16",             0xFF1FF06F);   // PDF 19쪽 리스팅의 j loop
    expectOk("jal ra, +2048",     0x001000EF);

    // 프로그램 단위 (라벨, two-pass)
    expectProgram("전방/후방 참조", {
        "start: beq a0, a1, end   # 전방 참조",
        "       addi a0, a0, 1",
        "end:   jal ra, start     # 후방 참조",
    }, {0x00B50463, 0x00150513, 0xFF9FF0EF});

    expectProgram("카운트다운 루프", {
        "loop:  addi a0, a0, -1",
        "       bne a0, zero, loop",
    }, {0xFFF50513, 0xFE051EE3});

    expectProgram("PDF 19쪽 루프(j loop)", {
        "loop: lw t2, 0(t1)",
        "      addi t2, t2, 1",
        "      sw t2, 0(t1)",
        "      sw t2, 0(t0)",
        "      j loop",
    }, {0x00032383, 0x00138393, 0x00732023, 0x0072A023, 0xFF1FF06F});

    // ---- li / la ----
    expectProgram("li 12비트 이내 (1개)", {"li t0, 5", "li t0, -2048", "li t0, 2047", "li a0, 'A'"},
                  {0x00500293, 0x80000293, 0x7FF00293, 0x04100513});
    expectProgram("li 큰 값 (lui+addi)", {"li t0, 0x12345FFF"}, {0x123462B7, 0xFFF28293});   // PDF 12쪽
    expectProgram("li _stack_top", {"li sp, _stack_top"}, {0x00040137, 0x00010113});       // PDF 19쪽
    expectProgram("li 0xFF200000", {"li t0, 0xFF200000"}, {0xFF2002B7, 0x00028293});        // PDF 19쪽
    expectProgram("li 2048 경계", {"li t0, 2048"}, {0x000012B7, 0x80028293});
    expectProgram("li 0xFFFFFFFF = -1", {"li t0, 0xFFFFFFFF"}, {0xFFF00293});
    expectProgram("li 0x80000000", {"li t0, 0x80000000"}, {0x800002B7, 0x00028293});

    expectProgram("li 가 2개일 때 뒤 라벨 주소", {
        "      li t0, 0x12345FFF   # 0x10000, 0x10004",
        "here: j here              # 0x10008",
    }, {0x123462B7, 0xFFF28293, 0x0000006F});
    expectProgram("li 가 1개일 때 뒤 라벨 주소", {
        "      li t0, 5            # 0x10000",
        "here: j here              # 0x10004",
    }, {0x00500293, 0x0000006F});

    expectProgram("PDF 19쪽 리스팅 (li, la, j)", {
        "_start: li sp, _stack_top",
        "        li t0, 0xFF200000",
        "        la t1, count",
        "loop:   lw t2, 0(t1)",
        "        addi t2, t2, 1",
        "        sw t2, 0(t1)",
        "        sw t2, 0(t0)",
        "        j loop",
        "        nop",
        "count:  nop",
    }, {0x00040137, 0x00010113, 0xFF2002B7, 0x00028293, 0x00000317, 0x02030313,
        0x00032383, 0x00138393, 0x00732023, 0x0072A023, 0xFF1FF06F, 0x00000013, 0x00000013});

    expectProgram("la 뒤쪽 라벨", {"x: nop", "la a0, x"}, {0x00000013, 0x00000517, 0xFFC50513});

    {   // la 의 hi 보정: 라벨이 +0x800 떨어짐 -> hi=1, lo=-2048
        vector<string> p = {"la a0, far"};
        for (int i = 0; i < 510; i++) p.push_back("nop");
        p.push_back("far: nop");
        vector<unsigned int> w; vector<string> e;
        bool ok = assembleProgram(p, w, e);
        cout << ((ok && w[0] == 0x00001517 && w[1] == 0x80050513) ? "OK   " : "FAIL ")
             << "프로그램: la 거리 +0x800 (auipc hi=1, addi lo=-2048)" << endl;
    }

    // ---- 수식 / 추가 가상 명령 (수업 예제에서 쓰이는 것들) ----
    expectProgram("수식: 우선순위 2+3*4", {"li t0, 2 + 3 * 4"}, {0x00E00293});
    expectProgram("수식: (1<<16)|(1<<18)", {"li t0, (1 << 16) | (1 << 18)"}, {0x000502B7, 0x00028293});
    expectProgram("수식: 0x80000000 | 16", {"li t1, 0x80000000 | 16"}, {0x80000337, 0x01030313});
    expectProgram("수식: -'a' + 10", {"addi a0, a0, -'a' + 10"}, {0xFA950513});
    expectProgram("수식: .equ 끼리 계산", {".equ SCREEN_H, 240", "li t1, SCREEN_H * 512 / 4"},
                  {0x00008337, 0x80030313});
    expectProgram("수식: 메모리 오프셋 (4*2)(sp)", {"lw t0, (4*2)(sp)"}, {0x00812283});
    expectProgram("csrs mie, t0", {"csrs mie, t0"}, {0x3042A073});
    expectProgram("bltz/bgtz/bgez/blez", {"bltz a0, +0", "bgtz a0, +0", "bgez a0, +0", "blez a0, +0"},
                  {0x00054063, 0x00A04063, 0x00055063, 0x00A05063});
    expectProgram("seqz/snez", {"seqz a0, a1", "snez a0, a1"}, {0x0015B513, 0x00B03533});
    expectProgramError("수식: 괄호 안 닫힘", {"li t0, (1 << 2"});
    expectProgramError("수식: 0 으로 나눔", {"li t0, 5 / 0"});
    expectProgramError("수식: 식이 불완전", {"addi t0, t0, 1 +"});

    expectProgramError("li 범위 초과", {"li t0, 0x100000000"});
    expectProgramError("li 미정의 심볼", {"li t0, abc"});
    expectProgramError("la 미정의 라벨", {"la t0, nowhere"});
    expectProgramError("li 피연산자 부족", {"li t0"});

    // ---- 지시어 / 영역 ----
    expectBytes("데이터 지시어", {
        ".data",
        "b:  .byte 1, -1, 255, 'x'",
        "    .align 2",
        "h:  .half 100, 250",
        "s:  .asciz \"rtos\"",
        "z:  .ascii \"ab\"",
    }, DATA, {1, 255, 255, 0x78, 100, 0, 250, 0, 'r', 't', 'o', 's', 0, 'a', 'b'});

    expectBytes("문자열 이스케이프", {".data", "m: .asciz \"hi\\n\\t\\\"q\\\"\\\\\""},
                DATA, {'h', 'i', 10, 9, '"', 'q', '"', '\\', 0});
    expectBytes("문자열 안의 # 와 쉼표", {".data", "m: .asciz \"a, #b\"   # 진짜 주석"},
                DATA, {'a', ',', ' ', '#', 'b', 0});
    expectBytes(".word 에 라벨과 .equ", {
        ".equ K, 14",
        ".text",
        "t:   nop",
        ".data",
        "tab: .word t, tab, K",
    }, DATA, {0x00, 0x00, 0x01, 0x00,  0x10, 0x00, 0x01, 0x00,  14, 0, 0, 0});
    expectBytes("영역 이어 붙이기 (.text/.data 번갈아)", {
        ".text", "nop", ".data", "d1: .word 1", ".text", "nop", ".data", "d2: .word 2",
    }, DATA, {1, 0, 0, 0, 2, 0, 0, 0});
    expectBytes(".space 는 0 으로", {".data", "a: .byte 7", ".space 3", "b: .byte 9"},
                DATA, {7, 0, 0, 0, 9});

    {   // .bss: 파일에 안 들어가고 크기만 계산
        Program p; vector<string> e;
        bool ok = assembleProgram({"nop", ".bss", "buf: .space 128", ".align 4", "stk: .space 64"}, p, e);
        bool pass = ok && makeImage(p).size() == 4 && p.syms["buf"] == 0x10010 &&
                    p.bssEnd == 0x10010 + 128 + 64 && p.syms["_bss_start"] == 0x10010;
        cout << (pass ? "OK   " : "FAIL ") << "영역 바이트: .bss 는 파일에 없고 크기만 예약" << endl;
    }
    {   // bin = text ‖ 패딩 ‖ data  (data 는 16바이트 경계에서 시작)
        Program p; vector<string> e;
        bool ok = assembleProgram({"nop", ".data", "v: .word 0x11223344"}, p, e);
        vector<unsigned char> img = makeImage(p);
        bool pass = ok && img.size() == 0x14 && img[0x10] == 0x44 && img[0x13] == 0x11 &&
                    img[4] == 0 && p.syms["v"] == 0x10010 && p.syms["_data_start"] == 0x10010;
        cout << (pass ? "OK   " : "FAIL ") << "영역 바이트: text 뒤 16바이트 패딩, data 이어붙임" << endl;
    }

    expectProgram("_data_start 심볼", {
        "li t0, _data_start", "nop", ".data", "msg: .word 7",
    }, {0x000102B7, 0x01028293, 0x00000013});          // _data_start = 0x10010
    expectProgram(".equ 작은 값 -> li 1개", {".equ N, 5", "li t0, N", "x: j x"}, {0x00500293, 0x0000006F});
    expectProgram(".equ 큰 값 -> li 2개", {".equ LEDR, 0xFF200000", "li t0, LEDR"}, {0xFF2002B7, 0x00028293});
    expectProgram("첫 줄에 지시어가 없으면 .text", {"_start: nop"}, {0x00000013});

    // PDF 21쪽 예제 (스위치 -> LED).  기대값은 앞서 검증한 Python 어셈블러 결과
    expectBytes("PDF 21쪽 예제 text", {
        ".equ LEDR, 0xFF200000", ".equ SW, 0xFF200040", ".globl _start", ".text",
        "_start: li sp, _stack_top", "        li s0, SW", "        li s1, LEDR", "        la s2, count",
        "main:   lw a0, 0(s0)      # 스위치", "        call show", "        lw t0, 0(s2)",
        "        addi t0, t0, 1", "        sw t0, 0(s2)      # count++", "        j main",
        "show:   sw a0, 0(s1)      # LED 출력", "        ret",
        ".data", "count: .word 0",
    }, DATA, {0, 0, 0, 0});
    expectProgram("PDF 21쪽 예제 명령어", {
        ".equ LEDR, 0xFF200000", ".equ SW, 0xFF200040", ".globl _start", ".text",
        "_start: li sp, _stack_top", "        li s0, SW", "        li s1, LEDR", "        la s2, count",
        "main:   lw a0, 0(s0)", "        call show", "        lw t0, 0(s2)",
        "        addi t0, t0, 1", "        sw t0, 0(s2)", "        j main",
        "show:   sw a0, 0(s1)", "        ret", ".data", "count: .word 0",
    }, {0x00040137, 0x00010113, 0xFF200437, 0x04040413, 0xFF2004B7, 0x00048493,
        0x00000917, 0x02890913, 0x00042503, 0x014000EF, 0x00092283, 0x00128293,
        0x00592023, 0xFEDFF06F, 0x00A4A023, 0x00008067});

    expectProgramError(".bss 에 .word", {".bss", "x: .word 1"});
    expectProgramError(".bss 에 명령", {".bss", "nop"});
    expectProgramError(".equ 재정의", {".equ A, 1", ".equ A, 2"});
    expectProgramError("라벨과 .equ 이름 충돌", {"A: nop", ".equ A, 2"});
    expectProgramError("미리 정의된 심볼 재정의", {".equ _stack_top, 1"});
    expectProgramError("지원하지 않는 지시어", {".section .rodata"});
    expectProgramError(".byte 범위 초과", {".data", ".byte 256"});
    expectProgramError(".half 범위 초과", {".data", ".half 70000"});
    expectProgramError(".asciz 따옴표 없음", {".data", ".asciz hello"});
    expectProgramError(".space 음수", {".data", ".space -1"});
    expectProgramError("정렬 안 된 명령", {".byte 1", "nop"});
    expectProgramError(".word 미정의 심볼", {".data", ".word nowhere"});
    expectProgramError(".equ 가 라벨을 참조", {"x: nop", ".equ Y, x"});

    expectProgramError("미정의 라벨", {"j nowhere"});
    expectProgramError("중복 라벨",   {"a: addi t0, t0, 1", "a: addi t0, t0, 2"});
    expectProgramError("홀수 오프셋", {"beq a0, a1, +3"});
    expectProgramError("분기 거리 초과", {"beq a0, a1, +4096"});
    expectProgramError("jal 거리 초과", {"jal ra, +1048576"});

    // 오류
    expectError("mv a0");                // 가상 명령 피연산자 부족
    expectError("nop a0");
    expectError("ret a0");
    expectError("bgt a0, a1");
    expectError("ecall a0");             // 피연산자가 있으면 오류
    expectError("csrrsi x0, mstatus, 32");   // 5비트 초과
    expectError("csrrw x0, foo, t0");    // 모르는 CSR 이름
    expectError("csrrw x0, 0x1000, t0"); // CSR 번호 범위
    expectError("lui t0, 0x100000");     // 20비트 초과
    expectError("lui t0");               // 피연산자 부족
    expectError("sw t0, 2048(sp)");      // 스토어 오프셋 범위
    expectError("sw t0, 8");             // 형식 오류
    expectError("addi t0, t0, 5000");    // 범위 초과
    expectError("addi t0, t0, -2049");
    expectError("slli t0, t0, 32");      // shamt 범위
    expectError("lw t0, 4096(sp)");      // 오프셋 범위
    expectError("lw t0, 4 sp");          // 형식 오류
    expectError("addi t0, t0, abc");     // 숫자 아님
    expectError("addi t0, t0");          // 피연산자 부족
    expectError("lw x32, 0(sp)");        // 레지스터 오류

    // 리스팅 출력 예 (주소 / 기계어 / 소스)
    cout << endl << "---- 리스팅 ----" << endl;
    printProgram({
        ".equ LEDR, 0xFF200000",
        ".globl _start",
        ".text",
        "_start: li sp, _stack_top",
        "        li t0, LEDR",
        "        la t1, count",
        "loop:   lw t2, 0(t1)",
        "        addi t2, t2, 1",
        "        sw t2, 0(t1)",
        "        sw t2, 0(t0)",
        "        j loop",
        ".data",
        "count:  .word 0",
        "msg:    .asciz \"rtos\"",
        ".bss",
        "buf:    .space 128",
    });
}

// ---------- 파일 입출력 ----------
// 사용법:  asm prog.s [-o prog.bin] [-l prog.lst] [--no-lst]      (인자 없이 실행하면 자체 테스트)
int main(int argc, char** argv) {
    if (argc < 2) { runTests(); return 0; }

    string in, outBin, outLst;
    bool wantLst = true;
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        if (a == "-o" && i + 1 < argc) outBin = argv[++i];
        else if (a == "-l" && i + 1 < argc) outLst = argv[++i];
        else if (a == "--no-lst") wantLst = false;
        else if (a == "--test") { runTests(); return 0; }
        else in = a;
    }
    if (in.empty()) { cerr << "사용법: asm prog.s [-o prog.bin] [-l prog.lst] [--no-lst]" << endl; return 1; }

    // 입력 이름에서 확장자를 뗀 기본 이름
    string stem = in;
    size_t dot = stem.find_last_of('.');
    size_t slash = stem.find_last_of("/\\");
    if (dot != string::npos && (slash == string::npos || dot > slash)) stem = stem.substr(0, dot);
    if (outBin.empty()) outBin = stem + ".bin";
    if (outLst.empty()) outLst = stem + ".lst";

    ifstream f(in);
    if (!f) { cerr << in << ": 파일을 열 수 없음" << endl; return 1; }
    vector<string> lines;
    string line;
    while (getline(f, line)) lines.push_back(line);

    Program p; vector<string> errors;
    if (!assembleProgram(lines, p, errors)) {
        for (auto& e : errors) cerr << in << ":" << e << endl;
        cerr << "오류 " << errors.size() << "개: .bin 을 만들지 않았습니다." << endl;
        return 1;                                  // 오류가 있으면 .bin 을 쓰지 않는다
    }

    vector<unsigned char> img = makeImage(p);
    ofstream bin(outBin, ios::binary);             // 16진 텍스트가 아니라 진짜 바이트
    bin.write((const char*)img.data(), (streamsize)img.size());
    bin.close();
    cout << outBin << ": " << img.size() << " bytes (text " << p.image[TEXT].size()
         << ", data " << p.image[DATA].size() << ", bss " << p.bssEnd - p.base[BSS] << ")";

    if (wantLst) {
        ofstream lst(outLst);
        writeListing(p, lst);
        cout << ", " << outLst;
    }
    cout << endl;
    return 0;
}
