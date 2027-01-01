/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include "ast_api.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#if defined(__ELF__)
#include <dlfcn.h>
#endif

#include "cangjie/Basic/DiagnosticEmitter.h"
#include "cangjie/Basic/Print.h"
#include "cangjie/Basic/SourceManager.h"
#include "cangjie/Frontend/CompilerInstance.h"
#include "cangjie/Macro/MacroCommon.h"
#include "cangjie/Macro/NodeSerialization.h"
#include "cangjie/Macro/TokenSerialization.h"
#include "cangjie/Parse/Parser.h"

using namespace Cangjie;
using StdAst::ParseRes;

extern "C" {
// A host compiler that is not the reference C++ implementation cannot pass a real MacroCall*
// through the macro context handle. Such a host registers its own implementations of every
// context-dependent entry point before evaluating any macro; the entry points below then forward
// to the host table. Without registration the reference behaviour is unchanged. On ELF hosts the
// same redirection happens implicitly through symbol interposition; PE binds these calls inside
// this module at link time, so the redirection must be explicit.
struct CJMacroHostCallbacks {
    uint64_t structSize; // must equal sizeof(CJMacroHostCallbacks); rejects layout skew
    ParseRes* (*astLex)(void* fptr, const char* code, int64_t codeLen);
    ParseRes* (*astParseExpr)(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter);
    ParseRes* (*astParsePattern)(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter);
    ParseRes* (*astParseType)(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter);
    ParseRes* (*astParseDecl)(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter);
    ParseRes* (*astParsePropMemberDecl)(void* fptr, const uint8_t* tokensBytes);
    ParseRes* (*astParsePrimaryConstructor)(void* fptr, const uint8_t* tokensBytes);
    ParseRes* (*astParseTopLevel)(void* fptr, const uint8_t* tokensBytes);
    bool (*checkParentContext)(void* fptr, char* parent, bool report);
    void (*setItemInfo)(void* fptr, char* key, void* value, uint8_t type);
    void*** (*getChildMessages)(void* fptr, char* children);
    void (*getMacroPosition)(void* fptr, unsigned int* fileID, int* line, int* column);
    uint8_t (*astDiagReport)(
        void* fptr, const int* level, const uint8_t* tokensBytes, const char* message, const char* hint);
};
}

namespace {
std::atomic<const CJMacroHostCallbacks*> g_macroHostCallbacks{nullptr};

#if defined(__linux__) && defined(__GLIBC__)
extern "C" int __cxa_thread_atexit_impl(void (*)(void*), void*, void*);
using CleanerRegistrar = int (*)(void (*)(void*), void*, void*);
using SetCleanerOwner = int (*)(CleanerRegistrar);
std::atomic<SetCleanerOwner> g_hostCleanerOwner{nullptr};

void PrepareHostCleanerOwner()
{
    auto setOwner = g_hostCleanerOwner.load(std::memory_order_acquire);
    if (setOwner != nullptr && setOwner(__cxa_thread_atexit_impl) != 0) {
        // Never enter the host's N2C stub after a conflicting registration.
        std::fputs("macro host cleaner registrar conflict before managed entry\n", stderr);
        std::abort();
    }
}
using NativeTask = void* (*)(void*);
struct HostTask {
    NativeTask callback;
    void* argument;
};
void* RunHostTask(void* argument)
{
    auto* task = static_cast<HostTask*>(argument);
    const HostTask saved = *task;
    delete task;
    PrepareHostCleanerOwner();
    return saved.callback(saved.argument);
}
#else
void PrepareHostCleanerOwner() {}
#endif

const CJMacroHostCallbacks* GetMacroHostCallbacks()
{
    PrepareHostCleanerOwner();
    return g_macroHostCallbacks.load(std::memory_order_acquire);
}
} // namespace

extern "C" bool CJ_MacroCall_RegisterHostCallbacks(const CJMacroHostCallbacks* table)
{
    if (table == nullptr || table->structSize != sizeof(CJMacroHostCallbacks)) {
        return false;
    }
    g_macroHostCallbacks.store(table, std::memory_order_release);
    return true;
}

#if defined(__linux__) && defined(__GLIBC__)
// Separate versioned native entry: the existing context table remains ABI v1.
// New isolated hosts must resolve all three entries before exposing a macro.
extern "C" bool CJ_MacroCall_RegisterCleanerOwnerV1(void* setter)
{
    if (setter == nullptr) { return false; }
    auto expected = static_cast<SetCleanerOwner>(nullptr);
    const auto requested = reinterpret_cast<SetCleanerOwner>(setter);
    return g_hostCleanerOwner.compare_exchange_strong(expected, requested,
        std::memory_order_release, std::memory_order_acquire) || expected == requested;
}

extern "C" void* CJ_MacroCall_RunHostTaskV1(void* run, void* callback, void* argument)
{
    if (run == nullptr || callback == nullptr || g_hostCleanerOwner.load(std::memory_order_acquire) == nullptr) {
        return nullptr;
    }
    auto* task = new (std::nothrow) HostTask{reinterpret_cast<NativeTask>(callback), argument};
    if (task == nullptr) { return nullptr; }
    auto submit = reinterpret_cast<void* (*)(NativeTask, void*)>(run);
    void* handle = submit(RunHostTask, task);
    if (handle == nullptr) { delete task; }
    return handle;
}

struct HostResetNotify {
    int32_t (*callback)(void*, uint32_t, const uint8_t*, uintptr_t, const uint8_t*, uintptr_t);
    void* argument;
};
extern "C" int32_t CJ_MacroCall_ResetNotifyV1(void* context, uint32_t kind,
    const uint8_t* type, uintptr_t typeLength, const uint8_t* message, uintptr_t messageLength)
{
    if (context == nullptr) { return -1; }
    PrepareHostCleanerOwner();
    auto* notify = static_cast<HostResetNotify*>(context);
    return notify->callback(notify->argument, kind, type, typeLength, message, messageLength);
}
#endif

namespace {
// type is not an independent syntax. diagnosis engine does not provide a proper prompt message.
enum class ParseKind : uint8_t { EXPR, DECL, PROGRAM, PATTERN };

const std::string INVALID_POSITION_MSG = "There is a token with invalid position in the input.\n";
const uint8_t DIAG_REPORT_RANGE_ERROR = 1;
const uint8_t DIAG_REPORT_FILEID_ERROR = 2;
const int FLOAT64_PRECISION = 16;

void InitParseDiagnostic(DiagnosticEngine& diag, SourceManager& sm)
{
    diag.SetSourceManager(&sm);
    diag.SetDiagnoseStatus(true);
    diag.DisableScopeCheck();
    diag.SetDisableWarning(true);
    diag.EnableCheckRangeErrorCodeRatherICE();
}

/// get the compile options from MacroCall*, nullptr when there is no macro call context
const GlobalOptions* GetGlobalOptions(void* fptr)
{
    if (!fptr) {
        return nullptr;
    }
    auto mc = reinterpret_cast<MacroCall*>(fptr);
    return &mc->ci->invocation.globalOptions;
}

/// Lexer does not take compile options in its constructor, set the related ones here.
/// Local mode is enabled by default when there is no compile option context.
void SetLexerOptions(Lexer& lex, const GlobalOptions* opts)
{
    lex.SetLocalModeEnabled(!opts || opts->enableLocalMode);
    lex.SetEHEnabled(opts && opts->enableEH);
}

std::string ParseWithError(
    void* fptr, const std::vector<Token> oldTokens, ParseKind kind, ScopeKind scopeKind = ScopeKind::UNKNOWN_SCOPE)
{
    std::vector<Position> escapePosVec = {};
    MacroFormatter formatter = MacroFormatter(oldTokens, escapePosVec, 1);
    auto tokenStr = formatter.Produce(false);
    DiagnosticEngine diag;
    diag.EnableCheckRangeErrorCodeRatherICE();
    SourceManager sm;
    auto fileID = sm.AddSource("generate by tokens", tokenStr);
    diag.SetSourceManager(&sm);
    diag.SetDiagnoseStatus(true);
    if (scopeKind == ScopeKind::UNKNOWN_SCOPE) {
        diag.DisableScopeCheck();
    }
    diag.SetDisableWarning(true);
    Parser declParser(fileID, tokenStr, diag, sm, false, GetGlobalOptions(fptr));
    if (kind == ParseKind::PROGRAM) {
        declParser.ParseTopLevel();
    } else if (kind == ParseKind::EXPR) {
        declParser.ParseExprLibast();
    } else if (kind == ParseKind::PATTERN) {
        declParser.ParsePattern();
    } else {
        declParser.ParseDecl(scopeKind);
    }
    std::string outStr;
    auto ret = diag.GetCategoryDiagnosticsString(DiagCategory::PARSE, outStr);
    if (ret != DiagEngineErrorCode::NO_ERRORS) {
        diag.DisableCheckRangeErrorCodeRatherICE();
        return "DiagnEngineError occurs";
    }
    return outStr;
}

std::string LexWithError(void* fptr, const std::string code)
{
    DiagnosticEngine diag;
    diag.EnableCheckRangeErrorCodeRatherICE();
    SourceManager sm;
    auto fileID = sm.AddSource("generate by tokens", code);
    diag.SetSourceManager(&sm);
    diag.SetDiagnoseStatus(true);

    diag.SetDisableWarning(true);
    Lexer lex(fileID, code, diag, sm, false);
    SetLexerOptions(lex, GetGlobalOptions(fptr));
    auto tokens = lex.GetTokens();

    std::string outStr;
    auto ret = diag.GetCategoryDiagnosticsString(DiagCategory::LEX, outStr);
    if (ret != DiagEngineErrorCode::NO_ERRORS) {
        diag.DisableCheckRangeErrorCodeRatherICE();
        return "DiagnEngineError occurs";
    }
    return outStr;
}

static char* CloneString(const std::string s, const size_t size)
{
    auto ret = (char*)malloc(size * sizeof(char));
    if (ret == nullptr) {
        return nullptr;
    }
    std::copy(s.begin(), s.end(), ret);
    ret[size - 1] = '\0';
    return ret;
}

bool TrySetInvalidPositionError(DiagnosticEngine& diag, ParseRes* result)
{
    std::string errMsg;
    result->node = nullptr;
    auto ret = diag.GetCategoryDiagnosticsString(DiagCategory::PARSE, errMsg);
    if (ret == DiagEngineErrorCode::NO_ERRORS) {
        return false;
    }
    diag.DisableCheckRangeErrorCodeRatherICE();
    result->eMsg = CloneString(INVALID_POSITION_MSG, INVALID_POSITION_MSG.size() + 1);
    return true;
}

ParseRes* FillSuccessParseRes(ParseRes* result, Ptr<AST::Node> node, int64_t* tokenCounter, size_t processedTokens)
{
    NodeSerialization::NodeWriter nodeWriter(node);
    if (tokenCounter) {
        *tokenCounter = static_cast<int64_t>(processedTokens);
    }
    result->node = nodeWriter.ExportNode();
    result->eMsg = nullptr;
    return result;
}

void TryCombineDoubleArrow(MacroCall* macCall, std::vector<Token> inputTokens, std::vector<Token>& outputTokens)
{
    auto token0 = inputTokens[0];
    auto token1 = inputTokens[1];
    if (token0.End().column == token1.Begin().column) {
        // >= > trans to > =>
        if (token0.kind == TokenKind::GE) {
            token0 = Token(TokenKind::GT, ">", token0.Begin(), token0.Begin() + Len(TokenKind::GT));
            token1 = Token(TokenKind::DOUBLE_ARROW, "=>", token0.Begin() + Len(TokenKind::GT), token1.End());
        } else { // >>= > trans to >> =>
            token0 = Token(TokenKind::RSHIFT, ">>", token0.Begin(), token0.Begin() + Len(TokenKind::RSHIFT));
            token1 = Token(TokenKind::DOUBLE_ARROW, "=>", token0.Begin() + Len(TokenKind::RSHIFT), token1.End());
        }
    }
    if (macCall != nullptr) {
        token0 = Token(token0.kind, token0.Value(), macCall->GetBeginPos(), macCall->GetEndPos());
        token1 = Token(token1.kind, token1.Value(), macCall->GetBeginPos(), macCall->GetEndPos());
    }
    outputTokens.emplace_back(token0);
    outputTokens.emplace_back(token1);
    return;
}
} // namespace

extern "C" {
ParseRes* CJ_AST_Lex(void* fptr, const char* code, int64_t codeLen)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astLex(fptr, code, codeLen);
    }
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    DiagnosticEngine diag;
    SourceManager sm;
    diag.SetSourceManager(&sm);
    diag.SetDiagnoseStatus(true);
    diag.SetDisableWarning(true);
    std::string cangjieCode(code, static_cast<size_t>(codeLen));
    Lexer lex(cangjieCode, diag, sm, false, false);
    SetLexerOptions(lex, GetGlobalOptions(fptr));
    std::vector<Token> tokens{};

    MacroCall* macCall = nullptr;
    if (fptr != nullptr) {
        macCall = reinterpret_cast<MacroCall*>(fptr);
    }
    while (true) {
        if (lex.Seeing({TokenKind::GE, TokenKind::GT}, false, false) || lex.Seeing({TokenKind::RSHIFT_ASSIGN, TokenKind::GT}, false, false)) {
            auto geToken = lex.Next();
            auto gtToken = lex.Next();
            TryCombineDoubleArrow(macCall, {geToken, gtToken}, tokens);
            continue;
        }
        Token token = lex.Next();
        if (macCall == nullptr) {
            tokens.emplace_back(token);
        } else {
            auto tk = Token(token.kind, token.Value(), macCall->GetBeginPos(), macCall->GetEndPos());
            tk.isSingleQuote = token.isSingleQuote;
            if (token.kind == TokenKind::MULTILINE_RAW_STRING) {
                tk.delimiterNum = token.delimiterNum;
            }
            tokens.emplace_back(tk);
        }
        if (token.kind == TokenKind::END) {
            break;
        }
    }

    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    if (result == nullptr) {
        return nullptr;
    }
    if (diag.GetErrorCount()) {
        std::string errMsg;
        result->node = nullptr;
        errMsg = LexWithError(fptr, cangjieCode);
        result->eMsg = CloneString(errMsg, errMsg.size() + 1);
        return result;
    }
    result->node = TokenSerialization::GetTokensBytesWithHead(tokens);
    result->eMsg = nullptr;
    return result;
}

ParseRes* CJ_AST_ParseExpr(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParseExpr(fptr, tokensBytes, tokenCounter);
    }
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);
    DiagnosticEngine diag;
    SourceManager sm;
    InitParseDiagnostic(diag, sm);
    Parser parser(tokens, diag, sm, false, GetGlobalOptions(fptr));
    auto expr = parser.ParseExprLibast();
    while (parser.Skip(TokenKind::NL) || parser.Skip(TokenKind::SEMI)) {
    }

    // secondary parsing for printing error codes, and not modify return tokens position
    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    if (result == nullptr) {
        return nullptr;
    }
    if (diag.GetErrorCount()) {
        if (TrySetInvalidPositionError(diag, result)) {
            return result;
        }
        std::string errMsg = ParseWithError(fptr, tokens, ParseKind::EXPR);
        result->eMsg = (char*)malloc((errMsg.size() + 1) * sizeof(char));
        // result free on cangjie side
        if (result->eMsg == nullptr) {
            return result;
        }
        std::copy(errMsg.begin(), errMsg.end(), result->eMsg);
        result->eMsg[errMsg.size()] = '\0';
        return result;
    }
    NodeSerialization::NodeWriter nodeWriter(expr.get());
    if (tokenCounter) {
        *tokenCounter = static_cast<int64_t>(parser.GetProcessedTokens());
    }
    result->node = nodeWriter.ExportNode();
    result->eMsg = nullptr;
    return result;
}

ParseRes* CJ_AST_ParseAnnotationArguments(const uint8_t* tokensBytes)
{
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);
    DiagnosticEngine diag;
    SourceManager sm;
    InitParseDiagnostic(diag, sm);
    Parser parser(tokens, diag, sm, false);
    auto node = parser.ParseCustomAnnotation();

    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    // result free on cangjie side
    if (result == nullptr) {
        return nullptr;
    }
    NodeSerialization::NodeWriter nodeWriter(node.get());
    result->node = nodeWriter.ExportNode();
    result->eMsg = nullptr;
    return result;
}

ParseRes* CJ_AST_ParsePattern(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParsePattern(fptr, tokensBytes, tokenCounter);
    }
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);
    DiagnosticEngine diag;
    SourceManager sm;
    InitParseDiagnostic(diag, sm);
    Parser parser(tokens, diag, sm, false, GetGlobalOptions(fptr));
    auto node = parser.ParsePattern();

    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    // result free on cangjie side
    if (result == nullptr) {
        return nullptr;
    }
    if (diag.GetErrorCount()) {
        if (TrySetInvalidPositionError(diag, result)) {
            return result;
        }
        std::string errMsg = ParseWithError(fptr, tokens, ParseKind::PATTERN);
        result->eMsg = (char*)malloc((errMsg.size() + 1) * sizeof(char));
        // result free on cangjie side
        if (result->eMsg == nullptr) {
            return result;
        }
        std::copy(errMsg.begin(), errMsg.end(), result->eMsg);
        result->eMsg[errMsg.size()] = '\0';
        return result;
    }
    return FillSuccessParseRes(result, node.get(), tokenCounter, parser.GetProcessedTokens());
}

ParseRes* CJ_AST_ParseType(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParseType(fptr, tokensBytes, tokenCounter);
    }
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);
    DiagnosticEngine diag;
    SourceManager sm;
    InitParseDiagnostic(diag, sm);
    Parser parser(tokens, diag, sm, false, GetGlobalOptions(fptr));
    diag.EmitCategoryDiagnostics(DiagCategory::PARSE);
    auto node = parser.ParseType();

    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    // result free on cangjie side
    if (result == nullptr) {
        return nullptr;
    }
    if (diag.GetErrorCount()) {
        result->node = nullptr;
        result->eMsg = nullptr;
        std::string errMsg;
        auto ret = diag.GetCategoryDiagnosticsString(DiagCategory::PARSE, errMsg);
        if (ret != DiagEngineErrorCode::NO_ERRORS) {
            diag.DisableCheckRangeErrorCodeRatherICE();
            result->eMsg = CloneString(INVALID_POSITION_MSG, INVALID_POSITION_MSG.size() + 1);
            return result;
        }
        return result;
    }
    return FillSuccessParseRes(result, node.get(), tokenCounter, parser.GetProcessedTokens());
}

ParseRes* CJ_ParseDeclCommon(void* fptr, const uint8_t* tokensBytes, ScopeKind scopeKind, int64_t* tokenCounter)
{
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);
    DiagnosticEngine diag;
    SourceManager sm;
    diag.SetSourceManager(&sm);
    diag.SetDiagnoseStatus(true);
    // unknow_scope can not distingulish attribute is legal or not, so disable scope check.
    // such as FuncDecl in class can use open, topLevel can not.
    if (scopeKind == ScopeKind::UNKNOWN_SCOPE) {
        diag.DisableScopeCheck();
    }
    diag.SetDisableWarning(true);
    diag.EnableCheckRangeErrorCodeRatherICE();
    Parser declParser(tokens, diag, sm, false, GetGlobalOptions(fptr));
    // Using unknown_scope to differ normal parser and parser in libast. Normal parsing step has solid scope.
    auto decl = declParser.ParseDecl(scopeKind);

    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    // result free on cangjie side
    if (result == nullptr) {
        return nullptr;
    }
    if (diag.GetErrorCount()) {
        if (TrySetInvalidPositionError(diag, result)) {
            return result;
        }
        std::string errMsg = ParseWithError(fptr, tokens, ParseKind::DECL, scopeKind);
        result->eMsg = (char*)malloc((errMsg.size() + 1) * sizeof(char));
        // result free on cangjie side
        if (result->eMsg == nullptr) {
            return result;
        }
        std::copy(errMsg.begin(), errMsg.end(), result->eMsg);
        result->eMsg[errMsg.size()] = '\0';
        return result;
    }
    NodeSerialization::NodeWriter nodeWriter(decl.get());
    if (tokenCounter) {
        *tokenCounter = static_cast<int64_t>(declParser.GetProcessedTokens());
    }
    result->node = nodeWriter.ExportNode();
    result->eMsg = nullptr;
    return result;
}

ParseRes* CJ_AST_ParseDecl(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParseDecl(fptr, tokensBytes, tokenCounter);
    }
    return CJ_ParseDeclCommon(fptr, tokensBytes, ScopeKind::UNKNOWN_SCOPE, tokenCounter);
}

// Only the standalone receiver constructor needs the receiver field. The frozen
// macro host does not serialize it. Use the embedded parser with no foreign
// MacroCall pointer in that case; ordinary declarations still use the host.
__attribute__((visibility("hidden")))
ParseRes* CJ_AST_ParseReceiverDecl(void* fptr, const uint8_t* tokensBytes, int64_t* tokenCounter)
{
    if (GetMacroHostCallbacks()) {
        fptr = nullptr;
    }
#if defined(__ELF__)
    // In the base link map the host can supply CJ_AST_ParseDecl directly
    // without registering a table. Its context is just as opaque. Keep
    // reference compiler options only for a parser owned by this library.
    if (fptr) {
        Dl_info here {}, parser {};
        if (!dladdr(reinterpret_cast<void*>(&CJ_AST_ParseReceiverDecl), &here) ||
            !dladdr(dlsym(RTLD_DEFAULT, "CJ_AST_ParseDecl"), &parser) || here.dli_fbase != parser.dli_fbase) {
            fptr = nullptr;
        }
    }
#endif
    return CJ_ParseDeclCommon(fptr, tokensBytes, ScopeKind::UNKNOWN_SCOPE, tokenCounter);
}

ParseRes* CJ_AST_ParsePropMemberDecl(void* fptr, const uint8_t* tokensBytes)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParsePropMemberDecl(fptr, tokensBytes);
    }
    return CJ_ParseDeclCommon(fptr, tokensBytes, ScopeKind::PROP_MEMBER_GETTER_BODY, nullptr);
}

ParseRes* CJ_AST_ParsePrimaryConstructor(void* fptr, const uint8_t* tokensBytes)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParsePrimaryConstructor(fptr, tokensBytes);
    }
    return CJ_ParseDeclCommon(fptr, tokensBytes, ScopeKind::CLASS_BODY, nullptr);
}

ParseRes* CJ_AST_ParseTopLevel(void* fptr, const uint8_t* tokensBytes)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astParseTopLevel(fptr, tokensBytes);
    }
    Cangjie::ICE::TriggerPointSetter iceSetter(CompileStage::PARSE);
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);
    DiagnosticEngine diag;
    SourceManager sm;
    InitParseDiagnostic(diag, sm);
    Parser parser(tokens, diag, sm, false, GetGlobalOptions(fptr));
    auto file = parser.ParseTopLevel();
    ParseRes* result = (ParseRes*)malloc(sizeof(ParseRes));
    // result free on cangjie side
    if (result == nullptr) {
        return nullptr;
    }
    if (diag.GetErrorCount()) {
        if (TrySetInvalidPositionError(diag, result)) {
            return result;
        }
        std::string errMsg = ParseWithError(fptr, tokens, ParseKind::PROGRAM);
        result->eMsg = (char*)malloc((errMsg.size() + 1) * sizeof(char));
        // result free on cangjie side
        if (result->eMsg == nullptr) {
            return result;
        }
        std::copy(errMsg.begin(), errMsg.end(), result->eMsg);
        result->eMsg[errMsg.size()] = '\0';
        return result;
    }
    NodeSerialization::NodeWriter nodeWriter(file.get());
    result->node = nodeWriter.ExportNode();
    result->eMsg = nullptr;
    return result;
}

bool CJ_CheckParentContext(void* fptr, char* parent, bool report)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->checkParentContext(fptr, parent, report);
    }
    auto macCall = reinterpret_cast<MacroCall*>(fptr);
    return macCall->CheckParentContext(parent, report);
}

void CJ_SetItemInfo(void* fptr, char* key, void* value, uint8_t type)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        host->setItemInfo(fptr, key, value, type);
        return;
    }
    auto macCall = reinterpret_cast<MacroCall*>(fptr);
    macCall->SetItemMacroContext(key, value, type);
}

void*** CJ_GetChildMessages(void* fptr, char* children)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->getChildMessages(fptr, children);
    }
    auto macCall = reinterpret_cast<MacroCall*>(fptr);
    return macCall->GetChildMessagesFromMacroContext(children);
}

void CJ_CheckAddSpace(const uint8_t* tokBytes, bool* spaceFlag)
{
    std::vector<Token> tokens = TokenSerialization::GetTokensFromBytes(tokBytes);
    CJC_ASSERT(tokens.size() != 0);
    for (size_t loop = 0; loop < tokens.size() - 1; loop++) {
        spaceFlag[loop] = CheckAddSpace(tokens[loop], tokens[loop + 1]);
    }
    spaceFlag[tokens.size() - 1] = false;
}

void CJ_GetMacroPosition(void* fptr, unsigned int* fileID, int* line, int* column)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        host->getMacroPosition(fptr, fileID, line, column);
        return;
    }
    auto macCall = reinterpret_cast<MacroCall*>(fptr);
    auto pos = macCall->GetBeginPos();
    *fileID = pos.fileID;
    *line = pos.line;
    *column = pos.column;
    return;
}

uint8_t CJ_AST_DiagReport(
    void* fptr, const int* level, const uint8_t* tokensBytes, const char* message, const char* hint)
{
    if (const CJMacroHostCallbacks* host = GetMacroHostCallbacks()) {
        return host->astDiagReport(fptr, level, tokensBytes, message, hint);
    }
    if (fptr == nullptr) {
        return 0;
    }

    auto tokens = TokenSerialization::GetTokensFromBytes(tokensBytes);

    auto macCall = reinterpret_cast<MacroCall*>(fptr);
    auto invocation = macCall->GetInvocation().get();

    auto begin = invocation->atPos;
    auto end = invocation->macroCallDiagInfo.identifierPos + invocation->macroCallDiagInfo.fullName.size();
    // we optimize the display length because the printout doesn't look good caused by the last NL token.
    auto tokensEndPos = (tokens.empty()) ? end : tokens.back().End();
    if (!tokens.empty() && tokens.back().kind == TokenKind::NL) {
        tokensEndPos = tokens.back().Begin();
    }
    Range range = (tokens.empty()) ? MakeRange(begin, end) : MakeRange(tokens[0].Begin(), tokensEndPos);
    if (range.begin.fileID != macCall->GetBeginPos().fileID) {
        return DIAG_REPORT_FILEID_ERROR;
    }
    if (!tokens.empty() && (range.begin <= macCall->GetBeginPos() || range.end > macCall->GetEndPos())) {
        return DIAG_REPORT_RANGE_ERROR;
    }

    macCall->DiagReport(*level, range, message, hint);
    return 0;
}

extern char* CJ_AST_Float64ToCPointer(const double num)
{
    std::string s;
    std::stringstream stream;
    if (std::isfinite(num) && floorf(num) - num == 0) {
        stream << std::fixed << std::setprecision(1) << num;
    } else {
        stream << std::setprecision(FLOAT64_PRECISION) << num;
    }
    s = stream.str();
    return CloneString(s, s.size() + 1);
}
}
