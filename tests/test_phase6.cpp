#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

using namespace iyal;

IYAL_TEST(oop_class_lowering_to_struct_and_methods) {
    std::string src = R"(
        vagai BankAccount vaguppu {
            thani:
                balance : en;
            pothu:
                uruvakku(initial : en) {
                    suya.balance = initial;
                }
                seyal deposit(amount : en) : onrumillai {
                    suya.balance = suya.balance + amount;
                }
                seyal getBalance() : en {
                    thiruppu suya.balance;
                }
        }

        seyal thodakkam() : en {
            edu maari acc := BankAccount(100);
            acc.deposit(50);
            thiruppu acc.getBalance();
        }
    )";

    Lexer lex(src, "bank.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "bank_mod");
    IYAL_ASSERT(cg.generate(*prog));
    std::string ir = cg.emitIRString();

    IYAL_ASSERT(ir.find("%BankAccount = type { i64 }") != std::string::npos);
    IYAL_ASSERT(ir.find("define void @BankAccount__uruvakku_0(ptr %suya, i64 %initial)") != std::string::npos);
    IYAL_ASSERT(ir.find("define void @BankAccount__deposit(ptr %suya, i64 %amount)") != std::string::npos);
    IYAL_ASSERT(ir.find("define i64 @BankAccount__getBalance(ptr %suya)") != std::string::npos);
}

IYAL_TEST(oop_thani_method_and_field_enforced) {
    std::string src = R"(
        vagai Vault vaguppu {
            thani:
                code : en;
                seyal secret() : en { thiruppu suya.code; }
            pothu:
                uruvakku(c : en) { suya.code = c; }
                seyal open() : en { thiruppu suya.secret(); }
        }

        seyal thodakkam() : en {
            edu v := Vault(7);
            thiruppu v.secret();
        }
    )";
    Lexer lex(src, "vault.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(sema.hasErrors());
}

int main() {
    return iyal_test::runAll();
}
