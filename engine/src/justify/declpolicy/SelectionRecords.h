#pragma once

#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>

#include <digitalkhatt/justify/declpolicy/DeclPolicyJustifier.h>

namespace digitalkhatt::justify::decl {

using PositionRecords = std::map<std::string, DeclPolicyRecordedPosition>;

inline const RuleSelection* selectedRule(const SelectionPolicy& selection, JustificationRuleId rule) {
  const auto it = std::ranges::find(selection.rules, rule, &RuleSelection::rule);
  return it == selection.rules.end() ? nullptr : &*it;
}

// Fixed steps, pool trials and accepted candidates use the same word records.
struct SelectionSite {
  const SelectionPolicy& selection;
  const RuleSelection* choice;
  DeclPolicyRecordedPosition position;

  bool allowed(const PositionRecords& records, bool continuing = false) const {
    if (!choice) return false;
    // A continuation can satisfy a requirement with its own record. Ignore
    // that record only for exclusions, and only at the exact recorded site.
    const auto previous = [&](const std::string& name) -> const DeclPolicyRecordedPosition* {
      auto found = records.find(name);
      if (found == records.end()) return nullptr;
      const auto& other = found->second;
      if (continuing && (name == selection.record || name == choice->record) &&
          other.subwordIndex == position.subwordIndex && other.baseIndex == position.baseIndex)
        return nullptr;
      return &other;
    };
    const auto passes = [&](const auto& constraints) {
      for (const auto& name : constraints.requireRecorded)
        if (!records.contains(name)) return false;
      for (const auto& name : constraints.forbidRecorded)
        if (previous(name)) return false;
      for (const auto& name : constraints.differentSubword)
        if (auto* p = previous(name); p && p->subwordIndex == position.subwordIndex) return false;
      for (const auto& name : constraints.differentPosition)
        if (auto* p = previous(name); p && p->subwordIndex == position.subwordIndex && p->baseIndex == position.baseIndex) return false;
      for (const auto& name : constraints.notAdjacent)
        if (auto* p = previous(name); p && p->subwordIndex == position.subwordIndex && std::abs(p->baseIndex - position.baseIndex) == 1) return false;
      return true;
    };
    return passes(selection) && passes(*choice);
  }

  void record(PositionRecords& records) const {
    if (!selection.record.empty()) records.insert_or_assign(selection.record, position);
    if (choice && !choice->record.empty()) records.insert_or_assign(choice->record, position);
  }
};

}  // namespace digitalkhatt::justify::decl
