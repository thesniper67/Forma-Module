#include "client/env/libs/script/disasm.hpp"

#include "core/roblox/offsets/update.hpp"

#include <Luau/Bytecode.h>
#include <Luau/BytecodeUtils.h>
#include <lapi.h>
#include <ldebug.h>
#include <lobject.h>
#include <lualib.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace Script
{
namespace
{
// A live Proto never approaches these; the ceilings only stop a corrupted
// header from turning the walk into an unbounded read.
constexpr int MaxCodeWords = 1 << 22;
constexpr int MaxConstants = 1 << 20;
constexpr size_t MaxPrintedString = 48;
thread_local size_t g_StringPreviewMax = MaxPrintedString;

// Opcode names are kept as explicit (value, name) pairs: MSVC does not accept
// C++20 array designators, and a plain switch would need every enum listed
// twice. Lookup is a linear scan, which disassembly can afford.
struct OpcodeNameEntry
{
    LuauOpcode op;
    const char* name;
};

const OpcodeNameEntry kOpcodeNames[] = {
    {LOP_NOP, "NOP"},
    {LOP_BREAK, "BREAK"},
    {LOP_LOADNIL, "LOADNIL"},
    {LOP_LOADB, "LOADB"},
    {LOP_LOADN, "LOADN"},
    {LOP_LOADK, "LOADK"},
    {LOP_MOVE, "MOVE"},
    {LOP_GETGLOBAL, "GETGLOBAL"},
    {LOP_SETGLOBAL, "SETGLOBAL"},
    {LOP_GETUPVAL, "GETUPVAL"},
    {LOP_SETUPVAL, "SETUPVAL"},
    {LOP_CLOSEUPVALS, "CLOSEUPVALS"},
    {LOP_GETIMPORT, "GETIMPORT"},
    {LOP_GETTABLE, "GETTABLE"},
    {LOP_SETTABLE, "SETTABLE"},
    {LOP_GETTABLEKS, "GETTABLEKS"},
    {LOP_SETTABLEKS, "SETTABLEKS"},
    {LOP_GETTABLEN, "GETTABLEN"},
    {LOP_SETTABLEN, "SETTABLEN"},
    {LOP_NEWCLOSURE, "NEWCLOSURE"},
    {LOP_NAMECALL, "NAMECALL"},
    {LOP_CALL, "CALL"},
    {LOP_RETURN, "RETURN"},
    {LOP_JUMP, "JUMP"},
    {LOP_JUMPBACK, "JUMPBACK"},
    {LOP_JUMPIF, "JUMPIF"},
    {LOP_JUMPIFNOT, "JUMPIFNOT"},
    {LOP_JUMPIFEQ, "JUMPIFEQ"},
    {LOP_JUMPIFLE, "JUMPIFLE"},
    {LOP_JUMPIFLT, "JUMPIFLT"},
    {LOP_JUMPIFNOTEQ, "JUMPIFNOTEQ"},
    {LOP_JUMPIFNOTLE, "JUMPIFNOTLE"},
    {LOP_JUMPIFNOTLT, "JUMPIFNOTLT"},
    {LOP_ADD, "ADD"},
    {LOP_SUB, "SUB"},
    {LOP_MUL, "MUL"},
    {LOP_DIV, "DIV"},
    {LOP_MOD, "MOD"},
    {LOP_POW, "POW"},
    {LOP_ADDK, "ADDK"},
    {LOP_SUBK, "SUBK"},
    {LOP_MULK, "MULK"},
    {LOP_DIVK, "DIVK"},
    {LOP_MODK, "MODK"},
    {LOP_POWK, "POWK"},
    {LOP_AND, "AND"},
    {LOP_OR, "OR"},
    {LOP_ANDK, "ANDK"},
    {LOP_ORK, "ORK"},
    {LOP_CONCAT, "CONCAT"},
    {LOP_NOT, "NOT"},
    {LOP_MINUS, "MINUS"},
    {LOP_LENGTH, "LENGTH"},
    {LOP_NEWTABLE, "NEWTABLE"},
    {LOP_DUPTABLE, "DUPTABLE"},
    {LOP_SETLIST, "SETLIST"},
    {LOP_FORNPREP, "FORNPREP"},
    {LOP_FORNLOOP, "FORNLOOP"},
    {LOP_FORGLOOP, "FORGLOOP"},
    {LOP_FORGPREP_INEXT, "FORGPREP_INEXT"},
    {LOP_FASTCALL3, "FASTCALL3"},
    {LOP_FORGPREP_NEXT, "FORGPREP_NEXT"},
    {LOP_NATIVECALL, "NATIVECALL"},
    {LOP_GETVARARGS, "GETVARARGS"},
    {LOP_DUPCLOSURE, "DUPCLOSURE"},
    {LOP_PREPVARARGS, "PREPVARARGS"},
    {LOP_LOADKX, "LOADKX"},
    {LOP_JUMPX, "JUMPX"},
    {LOP_FASTCALL, "FASTCALL"},
    {LOP_COVERAGE, "COVERAGE"},
    {LOP_CAPTURE, "CAPTURE"},
    {LOP_SUBRK, "SUBRK"},
    {LOP_DIVRK, "DIVRK"},
    {LOP_FASTCALL1, "FASTCALL1"},
    {LOP_FASTCALL2, "FASTCALL2"},
    {LOP_FASTCALL2K, "FASTCALL2K"},
    {LOP_FORGPREP, "FORGPREP"},
    {LOP_JUMPXEQKNIL, "JUMPXEQKNIL"},
    {LOP_JUMPXEQKB, "JUMPXEQKB"},
    {LOP_JUMPXEQKN, "JUMPXEQKN"},
    {LOP_JUMPXEQKS, "JUMPXEQKS"},
    {LOP_IDIV, "IDIV"},
    {LOP_IDIVK, "IDIVK"},
    {LOP_GETUDATAKS, "GETUDATAKS"},
    {LOP_SETUDATAKS, "SETUDATAKS"},
    {LOP_NAMECALLUDATA, "NAMECALLUDATA"},
    {LOP_NEWCLASSMEMBER, "NEWCLASSMEMBER"},
    {LOP_CALLFB, "CALLFB"},
    {LOP_CMPPROTO, "CMPPROTO"},
    {LOP_FASTPCALL, "FASTPCALL"},
    {LOP_NEWCLASS, "NEWCLASS"},
    {LOP_CONSTRUCT, "CONSTRUCT"},
    {LOP_FINCONSTRUCT, "FINCONSTRUCT"},
    {LOP_GETPRIVATEFIELD, "GETPRIVATEFIELD"},
    {LOP_SETPRIVATEFIELD, "SETPRIVATEFIELD"},
};

const char* OpcodeName(uint32_t op)
{
    for (const OpcodeNameEntry& entry : kOpcodeNames)
    {
        if (static_cast<uint32_t>(entry.op) == op)
            return entry.name;
    }
    return nullptr;
}

std::string Reg(int index)
{
    return "R" + std::to_string(index);
}

std::string Upval(int index)
{
    return "U" + std::to_string(index);
}

std::string QuoteString(const char* data, size_t length)
{
    std::string out;
    out.push_back('\'');

    const size_t limit = g_StringPreviewMax;
    const size_t shown = length < limit ? length : limit;
    for (size_t i = 0; i < shown; ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(data[i]);
        switch (ch)
        {
        case '\\':
            out += "\\\\";
            break;
        case '\'':
            out += "\\'";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (ch < 0x20 || ch >= 0x7f)
            {
                char escape[8];
                std::snprintf(escape, sizeof(escape), "\\x%02X", ch);
                out += escape;
            }
            else
            {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }

    if (shown < length)
        out += "...";
    out.push_back('\'');
    return out;
}

// k is only trusted when the caller validated sizek; an out-of-range index
// prints as "?" instead of dereferencing a corrupted table.
std::string ConstantText(const TValue* k, int sizek, int index)
{
    if (!k || index < 0 || index >= sizek)
        return "?";

    const TValue* value = &k[index];
    switch (value->tt)
    {
    case LUA_TNIL:
        return "nil";
    case LUA_TBOOLEAN:
        return bvalue(value) ? "true" : "false";
    case LUA_TNUMBER:
    {
        char buffer[40];
        std::snprintf(buffer, sizeof(buffer), "%.14g", nvalue(value));
        return buffer;
    }
    case LUA_TSTRING:
    {
        TString* str = tsvalue(value);
        return QuoteString(str->data, str->len);
    }
    case LUA_TTABLE:
        return "table";
    case LUA_TFUNCTION:
        return "function";
    case LUA_TTHREAD:
        return "thread";
    case LUA_TUSERDATA:
        return "userdata";
    case LUA_TVECTOR:
        return "vector";
    case LUA_TBUFFER:
        return "buffer";
    case LUA_TCLASS:
        return "class";
    case LUA_TOBJECT:
        return "object";
    default:
        return "?";
    }
}

std::string ConstantRef(const TValue* k, int sizek, int index)
{
    std::string out = "K" + std::to_string(index);
    out += " (";
    out += ConstantText(k, sizek, index);
    out += ')';
    return out;
}

// GETIMPORT AUX packs up to three 10-bit constant string indices; the top two
// bits carry how many are present.
std::string ImportPath(const TValue* k, int sizek, uint32_t aux)
{
    const int count = static_cast<int>(aux >> 30);
    std::string out;
    for (int i = 0; i < count && i < 3; ++i)
    {
        const int shift = 20 - i * 10;
        const int index = static_cast<int>((aux >> shift) & 1023);
        if (!k || index < 0 || index >= sizek)
            continue;

        const TValue* value = &k[index];
        if (!ttisstring(value))
            continue;
        TString* str = tsvalue(value);
        if (!out.empty())
            out.push_back('.');
        out.append(str->data, str->len);
    }
    return out.empty() ? "?" : out;
}

const char* CaptureName(int type)
{
    switch (type)
    {
    case LCT_VAL:
        return "VAL";
    case LCT_REF:
        return "REF";
    case LCT_UPVAL:
        return "UPVAL";
    default:
        return "?";
    }
}

std::string DescribeOp(const TValue* k, int sizek, int pc, uint32_t insn, uint32_t aux, bool hasAux)
{
    const uint32_t op = LUAU_INSN_OP(insn);
    const int a = static_cast<int>(LUAU_INSN_A(insn));
    const int b = static_cast<int>(LUAU_INSN_B(insn));
    const int c = static_cast<int>(LUAU_INSN_C(insn));
    const int d = LUAU_INSN_D(insn);
    const int e = LUAU_INSN_E(insn);
    const int auxInt = static_cast<int>(aux);
    const int notFlag = hasAux ? static_cast<int>(LUAU_INSN_AUX_NOT(aux)) : 0;

    // Line indices are 1-based word positions; jump targets are the 1-based
    // line the jump lands on.
    const int jumpTarget = pc + d + 2;
    const int fastTarget = pc + c + 3;

    switch (op)
    {
    case LOP_NOP:
    case LOP_BREAK:
    case LOP_NATIVECALL:
        return "-";

    case LOP_LOADNIL:
    case LOP_CLOSEUPVALS:
        return Reg(a);

    case LOP_LOADB:
    {
        std::string out = Reg(a) + (b ? " true" : " false");
        if (c)
            out += " +" + std::to_string(c);
        return out;
    }

    case LOP_LOADN:
        return Reg(a) + " " + std::to_string(d);

    case LOP_LOADK:
    case LOP_DUPTABLE:
    case LOP_DUPCLOSURE:
        return Reg(a) + " " + ConstantRef(k, sizek, d);

    case LOP_LOADKX:
        return Reg(a) + " " + ConstantRef(k, sizek, hasAux ? auxInt : 0);

    case LOP_MOVE:
    case LOP_NOT:
    case LOP_MINUS:
    case LOP_LENGTH:
        return Reg(a) + " " + Reg(b);

    case LOP_GETGLOBAL:
    case LOP_SETGLOBAL:
        return Reg(a) + " " + ConstantRef(k, sizek, auxInt);

    case LOP_GETUPVAL:
    case LOP_SETUPVAL:
        return Reg(a) + " " + Upval(b);

    case LOP_GETIMPORT:
        return Reg(a) + " " + ConstantRef(k, sizek, d) + " (" + ImportPath(k, sizek, aux) + ")";

    case LOP_GETTABLE:
    case LOP_SETTABLE:
    case LOP_ADD:
    case LOP_SUB:
    case LOP_MUL:
    case LOP_DIV:
    case LOP_MOD:
    case LOP_POW:
    case LOP_AND:
    case LOP_OR:
    case LOP_IDIV:
        return Reg(a) + " " + Reg(b) + " " + Reg(c);

    case LOP_GETTABLEKS:
    case LOP_SETTABLEKS:
    case LOP_NAMECALL:
        return Reg(a) + " " + Reg(b) + " " + ConstantRef(k, sizek, auxInt);

    case LOP_GETTABLEN:
    case LOP_SETTABLEN:
        return Reg(a) + " " + Reg(b) + " [" + std::to_string(c + 1) + "]";

    case LOP_NEWCLOSURE:
        return Reg(a) + " P" + std::to_string(d);

    case LOP_CALL:
        return Reg(a) + " nargs=" + (b ? std::to_string(b - 1) : std::string("all")) +
               " nresults=" + (c ? std::to_string(c - 1) : std::string("all"));

    case LOP_RETURN:
        return Reg(a) + " count=" + (b ? std::to_string(b - 1) : std::string("all"));

    case LOP_JUMP:
    case LOP_JUMPBACK:
        return "-> " + std::to_string(jumpTarget);

    case LOP_JUMPIF:
    case LOP_JUMPIFNOT:
        return Reg(a) + " -> " + std::to_string(jumpTarget);

    case LOP_JUMPIFEQ:
    case LOP_JUMPIFLE:
    case LOP_JUMPIFLT:
    case LOP_JUMPIFNOTEQ:
    case LOP_JUMPIFNOTLE:
    case LOP_JUMPIFNOTLT:
        return Reg(a) + " " + (hasAux ? Reg(auxInt) : std::string("R?")) + " -> " + std::to_string(jumpTarget);

    case LOP_ADDK:
    case LOP_SUBK:
    case LOP_MULK:
    case LOP_DIVK:
    case LOP_MODK:
    case LOP_POWK:
    case LOP_ANDK:
    case LOP_ORK:
    case LOP_IDIVK:
        return Reg(a) + " " + Reg(b) + " " + ConstantRef(k, sizek, c);

    case LOP_SUBRK:
    case LOP_DIVRK:
        return Reg(a) + " " + ConstantRef(k, sizek, b) + " " + Reg(c);

    case LOP_CONCAT:
        return Reg(a) + " " + Reg(b) + ".." + Reg(c);

    case LOP_NEWTABLE:
    {
        const int hashSize = (b >= 1 && b <= 30) ? (1 << (b - 1)) : 0;
        return Reg(a) + " hash=" + std::to_string(hashSize) + " array=" + std::to_string(hasAux ? auxInt : 0);
    }

    case LOP_SETLIST:
        return Reg(a) + " " + Reg(b) + " count=" + (c ? std::to_string(c - 1) : std::string("all")) +
               " index=" + std::to_string(hasAux ? auxInt : 0);

    case LOP_FORNPREP:
    case LOP_FORNLOOP:
    case LOP_FORGPREP:
    case LOP_FORGPREP_INEXT:
    case LOP_FORGPREP_NEXT:
        return Reg(a) + " -> " + std::to_string(jumpTarget);

    case LOP_FORGLOOP:
    {
        const int variables = hasAux ? auxInt & 0xff : 0;
        const bool ipairs = hasAux && (aux & 0x80000000u) != 0;
        return Reg(a) + " vars=" + std::to_string(variables) + (ipairs ? " ipairs" : "") + " -> " +
               std::to_string(jumpTarget);
    }

    case LOP_FASTCALL3:
    {
        const int reg2 = hasAux ? static_cast<int>(LUAU_INSN_AUX_A(aux)) : 0;
        const int reg3 = hasAux ? static_cast<int>(LUAU_INSN_AUX_B(aux)) : 0;
        return "builtin=" + std::to_string(a) + " " + Reg(b) + " " + Reg(reg2) + " " + Reg(reg3) + " -> " +
               std::to_string(fastTarget);
    }

    case LOP_GETVARARGS:
        return Reg(a) + " count=" + (b ? std::to_string(b - 1) : std::string("all"));

    case LOP_PREPVARARGS:
        return std::to_string(a);

    case LOP_JUMPX:
        return "-> " + std::to_string(pc + e + 2);

    case LOP_FASTCALL:
        return "builtin=" + std::to_string(a) + " -> " + std::to_string(fastTarget);

    case LOP_FASTCALL1:
        return "builtin=" + std::to_string(a) + " " + Reg(b) + " -> " + std::to_string(fastTarget);

    case LOP_FASTCALL2:
        return "builtin=" + std::to_string(a) + " " + Reg(b) + " " + Reg(hasAux ? auxInt : 0) + " -> " +
               std::to_string(fastTarget);

    case LOP_FASTCALL2K:
        return "builtin=" + std::to_string(a) + " " + Reg(b) + " " + ConstantRef(k, sizek, hasAux ? auxInt : 0) +
               " -> " + std::to_string(fastTarget);

    case LOP_COVERAGE:
        return std::to_string(e);

    case LOP_CAPTURE:
        return std::string(CaptureName(a)) + " " + std::to_string(b);

    case LOP_JUMPXEQKNIL:
        return Reg(a) + " not=" + std::to_string(notFlag) + " -> " + std::to_string(jumpTarget);

    case LOP_JUMPXEQKB:
        return Reg(a) + (hasAux && LUAU_INSN_AUX_KB(aux) ? " true" : " false") + " not=" + std::to_string(notFlag) +
               " -> " + std::to_string(jumpTarget);

    case LOP_JUMPXEQKN:
    case LOP_JUMPXEQKS:
        return Reg(a) + " " + ConstantRef(k, sizek, hasAux ? static_cast<int>(LUAU_INSN_AUX_KV(aux)) : 0) +
               " not=" + std::to_string(notFlag) + " -> " + std::to_string(jumpTarget);

    case LOP_GETUDATAKS:
    case LOP_SETUDATAKS:
    case LOP_NAMECALLUDATA:
        return Reg(a) + " " + Reg(b) + " " +
               ConstantRef(k, sizek, hasAux ? static_cast<int>(LUAU_INSN_AUX_KV16(aux)) : 0);

    case LOP_NEWCLASSMEMBER:
    {
        const bool isPrivate = (b & 1) != 0;
        std::string out = Reg(a) + (isPrivate ? " private " : " public ") + Reg(c);
        if (!isPrivate && hasAux)
            out += " " + ConstantRef(k, sizek, auxInt);
        return out;
    }

    case LOP_CALLFB:
        return Reg(a) + " nargs=" + (b ? std::to_string(b - 1) : std::string("all")) +
               " nresults=" + (c ? std::to_string(c - 1) : std::string("all")) +
               " fb=" + (hasAux ? std::to_string(auxInt) : std::string("?"));

    case LOP_CMPPROTO:
        return Reg(a) + " proto=" + std::to_string(hasAux ? auxInt : 0) + " -> " + std::to_string(jumpTarget);

    case LOP_FASTPCALL:
        return "pcall=" + std::to_string(a) + " nargs=" + std::to_string(b) + " -> " + std::to_string(fastTarget);

    case LOP_NEWCLASS:
    {
        std::string out = Reg(a) + " super=" + (b == 0xff ? std::string("none") : Reg(b)) + ((c & 1) ? " open" : "");
        if (hasAux)
            out += " " + ConstantRef(k, sizek, auxInt);
        return out;
    }

    case LOP_CONSTRUCT:
        return Reg(a) + " " + Reg(b) + " fb=" + std::to_string(hasAux ? auxInt : 0);

    case LOP_FINCONSTRUCT:
        return Reg(a) + " -> " + std::to_string(fastTarget);

    case LOP_GETPRIVATEFIELD:
        return Reg(a) + " " + Reg(b) + " " + Upval(c) + " offset=" + std::to_string(hasAux ? auxInt & 0xff : 0) +
               " static=" + std::to_string(hasAux ? static_cast<int>(LUAU_INSN_AUX_STATIC(aux)) : 0) +
               " namecall=" + std::to_string(hasAux ? static_cast<int>(LUAU_INSN_AUX_NAMECALL(aux)) : 0);

    case LOP_SETPRIVATEFIELD:
        return Reg(a) + " " + Reg(b) + " " + Upval(c) + " offset=" + std::to_string(hasAux ? auxInt & 0xff : 0);

    default:
    {
        std::string out = "A=" + std::to_string(a) + " B=" + std::to_string(b) + " C=" + std::to_string(c);
        if (hasAux)
            out += " AUX=" + std::to_string(aux);
        return out;
    }
    }
}

struct DecodedInsn
{
    uint32_t insn = 0;
    uint32_t aux = 0;
    bool hasAux = false;
    int length = 1;
};

// Proto code in a running client is stored with the client's wire opcode
// encoding (execution.cpp BytecodeEncoder: wire = LookupTable[op * 227]).
// Invert that permutation from the live table so the disassembly names the
// real Luau opcode instead of the wire byte.
uint32_t DecodeWireOpcode(uint32_t wire)
{
    static uint8_t reverse[256];
    static bool built = false;
    if (!built)
    {
        std::memset(reverse, 0xFF, sizeof(reverse));
        const auto table = reinterpret_cast<const uint8_t*>(Offsets::OpcodeLookupTable);
        if (table)
        {
            for (int op = 0; op < 256; ++op)
            {
                const uint8_t encoded = table[static_cast<uint8_t>(op * ClientOffsets::Bytecode::OpcodeWireMultiplier)];
                reverse[encoded] = static_cast<uint8_t>(op);
            }
        }
        built = true;
    }
    const uint8_t original = reverse[wire & 0xFF];
    return original == 0xFF ? wire : original;
}

DecodedInsn Decode(const Instruction* code, int sizecode, int pc)
{
    DecodedInsn decoded;
    decoded.insn = code[pc];
    // Keep the operands, replace the wire opcode with the real one.
    decoded.insn = (decoded.insn & ~0xFFu) | DecodeWireOpcode(LUAU_INSN_OP(decoded.insn));
    decoded.length = Luau::getOpLength(static_cast<LuauOpcode>(LUAU_INSN_OP(decoded.insn)));
    if (decoded.length < 1)
        decoded.length = 1;
    decoded.hasAux = decoded.length == 2 && pc + 1 < sizecode;
    if (decoded.hasAux)
        decoded.aux = code[pc + 1];
    return decoded;
}
} // namespace

struct DisassembleOptions
{
    bool recursive = true;
    bool showLines = true;
    bool showConstants = true;
    size_t stringPreviewMax = MaxPrintedString;
};

std::string ShortSource(const Proto* p)
{
    if (!p || !p->source)
        return "";
    char buffer[128];
    const char* shortSrc = luaO_chunkid(buffer, sizeof(buffer), getstr(p->source), p->source->len);
    return shortSrc ? std::string(shortSrc) : std::string();
}

void AppendProtoListing(std::string& out, Proto* p, int functionIndex, const DisassembleOptions& opts, int depth)
{
    if (!p || depth > 32)
        return;
    const std::string source = ShortSource(p);
    out += "Function " + std::to_string(functionIndex) + ": " + source + " (linedefined " +
           std::to_string(p->linedefined) + ", " + std::to_string(p->numparams) + " params, " +
           std::to_string(p->nups) + " upvalues)\n";

    const bool haveConstants = p->k && p->sizek > 0 && p->sizek <= MaxConstants;
    const TValue* k = haveConstants ? p->k : nullptr;
    const int sizek = haveConstants ? p->sizek : 0;

    if (opts.showConstants)
    {
        out += "  Constants:\n";
        if (sizek == 0)
        {
            out += "    (none)\n";
        }
        else
        {
            for (int i = 0; i < sizek; ++i)
                out += "    K" + std::to_string(i) + " = " + ConstantText(k, sizek, i) + "\n";
        }
    }

    out += "  Code:\n";
    const int sizecode = p->sizecode;
    for (int pc = 0; pc < sizecode && pc < MaxCodeWords;)
    {
        const DecodedInsn decoded = Decode(p->code, sizecode, pc);
        const char* name = OpcodeName(LUAU_INSN_OP(decoded.insn));
        std::string line;
        if (opts.showLines && p->lineinfo)
        {
            const int lineNumber = luaG_getline(p, pc);
            line += "[line " + std::to_string(lineNumber) + "] ";
        }
        line += std::to_string(pc + 1);
        line += "\t";
        line += name ? name : "UNKNOWN";
        line += "\t";
        line += DescribeOp(k, sizek, pc, decoded.insn, decoded.aux, decoded.hasAux);
        line += "\n";
        out += line;
        pc += decoded.length;
    }

    if (opts.recursive && p->p && p->sizep > 0)
    {
        static constexpr int MaxChildProtos = 4096;
        const int childCount = p->sizep > MaxChildProtos ? MaxChildProtos : p->sizep;
        for (int i = 0; i < childCount; ++i)
        {
            if (!p->p[i])
                continue;
            out += "\n";
            AppendProtoListing(out, p->p[i], functionIndex + 1 + i, opts, depth + 1);
        }
    }
}

int disassemble(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TFUNCTION);

    // Legacy raw mode stays available for callers that relied on the array
    // shape; the Volt/Kiss/Real API is a single formatted string.
    const bool rawMode = lua_isstring(L, 2) && std::strcmp(lua_tostring(L, 2), "raw") == 0;

    Closure* cl = clvalue(luaA_toobject(L, 1));
    if (!cl)
        luaL_argerror(L, 1, ("invalid closure"));
    if (cl->isC)
        luaL_error(L, ("cannot disassemble C closure"));

    Proto* p = cl->l.p;
    if (!p || !p->code || p->sizecode <= 0)
        luaL_argerror(L, 1, ("function has no bytecode"));
    if (p->sizecode > MaxCodeWords)
        luaL_argerror(L, 1, ("function bytecode is too large"));

    DisassembleOptions opts;
    if (lua_istable(L, 2))
    {
        auto readBool = [&](const char* name, bool& out)
        {
            lua_getfield(L, 2, name);
            if (lua_isboolean(L, -1))
                out = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
        };
        readBool("Recursive", opts.recursive);
        readBool("ShowLines", opts.showLines);
        readBool("ShowConstants", opts.showConstants);
        lua_getfield(L, 2, "StringPreviewMax");
        if (lua_isnumber(L, -1))
        {
            double v = lua_tonumber(L, -1);
            if (v >= 0.0 && v <= 4096.0)
                opts.stringPreviewMax = static_cast<size_t>(v);
        }
        lua_pop(L, 1);
    }

    if (rawMode)
    {
        const bool haveConstants = p->k && p->sizek > 0 && p->sizek <= MaxConstants;
        const TValue* k = haveConstants ? p->k : nullptr;
        const int sizek = haveConstants ? p->sizek : 0;
        const int sizecode = p->sizecode;
        int count = 0;
        for (int pc = 0; pc < sizecode; pc += Decode(p->code, sizecode, pc).length)
            ++count;
        lua_createtable(L, count, 0);
        int index = 0;
        for (int pc = 0; pc < sizecode;)
        {
            const DecodedInsn decoded = Decode(p->code, sizecode, pc);
            const char* name = OpcodeName(LUAU_INSN_OP(decoded.insn));
            lua_createtable(L, 0, 4);
            lua_pushstring(L, name ? name : "UNKNOWN");
            lua_setfield(L, -2, ("op"));
            lua_pushinteger(L, static_cast<lua_Integer>(LUAU_INSN_A(decoded.insn)));
            lua_setfield(L, -2, ("a"));
            lua_pushinteger(L, static_cast<lua_Integer>(LUAU_INSN_B(decoded.insn)));
            lua_setfield(L, -2, ("b"));
            lua_pushinteger(L, static_cast<lua_Integer>(LUAU_INSN_C(decoded.insn)));
            lua_setfield(L, -2, ("c"));
            if (decoded.hasAux)
            {
                lua_pushinteger(L, static_cast<lua_Integer>(static_cast<int32_t>(decoded.aux)));
                lua_setfield(L, -2, ("aux"));
            }
            lua_rawseti(L, -2, ++index);
            pc += decoded.length;
        }
        return 1;
    }

    const size_t previousPreview = g_StringPreviewMax;
    g_StringPreviewMax = opts.stringPreviewMax;
    std::string output;
    AppendProtoListing(output, p, 0, opts, 0);
    g_StringPreviewMax = previousPreview;
    if (output.empty() || output.back() != '\n')
        output.push_back('\n');
    lua_pushlstring(L, output.data(), output.size());
    return 1;
}
} // namespace Script
