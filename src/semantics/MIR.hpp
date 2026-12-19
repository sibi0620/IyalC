#pragma once

#include "ast/AST.hpp"
#include <string>
#include <vector>

namespace iyal {

class SemanticAnalyzer;

struct MIRInst {
    enum class Kind {
        Assign,
        Eval,
        Drop,
        Return,
        Branch,
        CondBr,
        Unreachable
    };

    Kind kind = Kind::Eval;
    std::string lhs;
    std::string rhs;
    int targetBB = -1;
    int falseBB = -1;
};

struct MIRBasicBlock {
    int id = 0;
    std::string label;
    std::vector<MIRInst> insts;

    bool isTerminated() const {
        if (insts.empty()) return false;
        Kind k = insts.back().kind;
        return k == Kind::Return || k == Kind::Branch || k == Kind::CondBr || k == Kind::Unreachable;
    }

    using Kind = MIRInst::Kind;
};

struct MIRFunction {
    std::string name;
    std::string returnType = "inmai";
    bool isVoid = true;
    bool hasMissingReturnPath = false;
    SourceLocation loc;
    std::vector<MIRBasicBlock> blocks;

    std::string dump() const;
};

struct MIRProgram {
    std::vector<MIRFunction> functions;

    std::string dump() const;
    bool emitToFile(const std::string& path, std::string& errOut) const;
};

class MIRBuilder {
public:
    static MIRProgram build(const Program& program, const SemanticAnalyzer& sema);
    static void optimizeFunction(MIRFunction& fn);
};

} // namespace iyal
