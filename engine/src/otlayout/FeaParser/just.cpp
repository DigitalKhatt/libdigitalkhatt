/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#include "feaast.h"
#include "just.h"
#include "GlyphVis.h"
#include <iostream>
#include "Subtable.h"
#include "ComplexChainSubtable.h"
#include <stack>

using namespace std;

namespace feayy {

  std::shared_ptr<RuleRegExp>  RuleRegExp::makeRepetition(int min, int max) {


    if (min == 0 && max == -1)
      return std::make_shared<RuleRegExpRepeat>(clone(), RuleRegExpRepeatType::STAR);
    if (min < 0 || (max != -1 && min > max) || (min == 0 && max == 0)) {
      throw std::runtime_error("bad repetition values");
    }

    PRuleRegExp ret;

    if (min != 0) {
      ret = this->clone();
      for (int i = 1; i < min; i++) {
        ret = std::make_shared<RuleRegExpConcat>(ret, this->clone());
      }
      if (max == -1) {
        ret = std::make_shared<RuleRegExpConcat>(ret, std::make_shared<RuleRegExpRepeat>(this->clone(), RuleRegExpRepeatType::STAR));
      }
      else {
        for (int i = min; i < max; i++) {
          ret = std::make_shared<RuleRegExpConcat>(ret, std::make_shared<RuleRegExpRepeat>(this->clone(), RuleRegExpRepeatType::OPT));
        }
      }
    }
    else {
      ret = std::make_shared<RuleRegExpRepeat>(this->clone(), RuleRegExpRepeatType::OPT);
      for (int i = min + 1; i < max; i++) {
        ret = std::make_shared<RuleRegExpConcat>(ret, std::make_shared<RuleRegExpRepeat>(this->clone(), RuleRegExpRepeatType::OPT));
      }
    }

    return ret;

  }

  std::shared_ptr<RuleRegExp> RuleRegExpGlyphSet::clone() {
    return make_shared<RuleRegExpGlyphSet>(element->clone());
  }

  void RuleRegExpLeaf::setBackupSequence(std::vector<BackupSequence>& sequences) {

    int add = dynamic_cast<RuleRegExpGlyphSet*>(this) || dynamic_cast<RuleRegExpANY*>(this) ? 1 : 0;
    if (!sequences.empty()) {
      for (auto& seq : sequences) {
        seq.sequence.push_back(shared_from_this());
        seq.glyphSetNumber += add;
      }
    }
    else {
      sequences.push_back({ {shared_from_this()},add });
    }
  }


  /*
  void RuleRegExpANY::setBackupSequence(std::vector<BackupSequence>& sequences) {
    int add = dynamic_cast<RuleRegExpGlyphSet*>(this) || dynamic_cast<RuleRegExpANY*>(this) ? 1 : 0;
    if (!sequences.empty()) {
      for (auto& seq : sequences) {
        seq.sequence.push_back(shared_from_this());
        seq.glyphSetNumber += add;
      }
    }
    else {
      sequences.push_back({ {shared_from_this()},add });
    }
  }*/

  GraphiteRule::GraphiteRule(PRuleRegExp lhs, PRuleRegExp rhs, PRuleRegExp ctx) : lhs{ lhs }, rhs{ rhs }, ctx{ ctx } {
    if (lhs != nullptr)
      lhs->parentRule_ = this;
    if (rhs != nullptr)
      rhs->parentRule_ = this;
    if (ctx != nullptr)
      ctx->parentRule_ = this;
  }


  void LookupDefinitionVisitor::accept(TableDefinition& tableDefinition) {

    if (tableDefinition.name == "complex" && lookup) {
      if (lookup->type != Lookup::none && lookup->type != Lookup::complexChain)
        throw std::runtime_error(lookup->name + ": cannot mix complex chaining with another lookup type");
      lookup->type = Lookup::complexChain;
      auto subtable = std::make_unique<ComplexChainSubtable>(lookup);
      subtable->name = lookup->name;
      tableDefinition.passes.front().compileComplexChain(*otlayout, *subtable);
      refLookups->insert(subtable->lookupNames.begin(), subtable->lookupNames.end());
      lookup->subtables.push_back(subtable.release());
      return;
    }

    std::unique_ptr<Lookup> standalone;
    Lookup* target = lookup;
    if (target) {
      if (tableDefinition.name != "sub" && tableDefinition.name != "pos")
        throw std::runtime_error("Expected table(sub) or table(pos) in " + target->name);
      const auto type = tableDefinition.name == "sub" ? Lookup::Type(Lookup::fsmgsub)
                                                      : Lookup::Type(Lookup::fsmgpos);
      if (target->type != Lookup::none && target->type != type)
        throw std::runtime_error("Cannot mix lookup types in " + target->name);
      target->type = type;
    } else {
      standalone = std::make_unique<Lookup>(otlayout);
      target = standalone.get();
      target->type = Lookup::fsmgsub;
      target->name = tableDefinition.name;
      otlayout->setDisabled(target);
    }

    for (auto& pass : tableDefinition.passes) {
      auto fsm = std::make_unique<FSMSubtable>(target);
      fsm->name = tableDefinition.name + std::to_string(pass.number());
      fsm->dfa = pass.computeDFA(*otlayout);
      target->subtables.push_back(fsm.release());
    }

    if (standalone && !target->subtables.empty()) otlayout->addTable(standalone.release());
  }



  

  void RuleRegExpConcat::accept(RuleRegExpVisitor& v) { v.accept(*this); }
  void RuleRegExpRepeat::accept(RuleRegExpVisitor& v) { v.accept(*this); }
  void RuleRegExpOr::accept(RuleRegExpVisitor& v) { v.accept(*this); }
  void RuleRegExpANY::accept(RuleRegExpVisitor& v) { v.accept(*this); }
  void RuleRegExpEndMarker::accept(RuleRegExpVisitor& v) { v.accept(*this); }
  void RuleRegExpAction::accept(RuleRegExpVisitor& v) { v.accept(*this); }
  void RuleRegExpGlyphSet::accept(RuleRegExpVisitor& v) { v.accept(*this); }

  void EqClassesVisitor::accept(RuleRegExpConcat& regExp) {
    regExp.lhs().accept(*this);
    regExp.rhs().accept(*this);
  };
  void EqClassesVisitor::accept(RuleRegExpRepeat& regExp) {
    regExp.innerExpr().accept(*this);
  };
  void EqClassesVisitor::accept(RuleRegExpOr& regExp) {
    regExp.lhs().accept(*this);
    regExp.rhs().accept(*this);
  };
  void EqClassesVisitor::accept(RuleRegExpANY&) {};
  void EqClassesVisitor::accept(RuleRegExpEndMarker&) {};
  void EqClassesVisitor::accept(RuleRegExpAction&) {};
  void EqClassesVisitor::accept(RuleRegExpGlyphSet& regExp) {

    eqClassesByGlyphSet.emplace(&regExp, std::set<int>{});

    auto glyphSet = regExp.getGlyphSet();

    if (glyphSet == nullptr) return;

    auto codes = glyphSet->getCachedCodes(otlayout);

    if (codes.empty()) return;

    std::vector<std::unordered_set<std::uint16_t>> newSets;
    for (auto& existing : eqClasses) {
      std::unordered_set<std::uint16_t> intersection;
      for (const auto code : codes) {
        if (existing.contains(code)) intersection.insert(code);
      }
      if (intersection.empty()) continue;

      for (const auto code : intersection) {
        existing.erase(code);
        codes.erase(code);
      }
      newSets.push_back(intersection);
      if (codes.empty()) break;
    }

    eqClasses.insert(eqClasses.end(), newSets.begin(), newSets.end());
    if (!codes.empty()) eqClasses.push_back(std::move(codes));



  };

  void EqClassesVisitor::generateClasses() {

    for (int i = 0; i < eqClasses.size(); i++) {
      auto eqClass = eqClasses[i];
      for (auto glyphId : eqClass) {
        glyphToClass.emplace(glyphId, i);
        for (auto& [symbol, classes] : eqClassesByGlyphSet) {
          auto glyphSet = symbol->getGlyphSet()->getCachedCodes(otlayout);
          if (glyphSet.contains(glyphId)) {
            classes.insert(i);
          }
        }
      }
    }
  }
}
