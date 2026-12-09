/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#ifndef VM_FSMDRIVER_H
#define VM_FSMDRIVER_H

#include  <functional>
#include <unordered_map>
#include <string>
#include <vector>

class OtLayout;
struct StandaloneFSMSubtable;
struct hb_buffer_t;
namespace OT {
  struct hb_ot_apply_context_t;
}


struct FSMDriver  {
public:

	struct Pos {
		int state;
		int pos;
	};

	using ActionType = std::function<void(hb_buffer_t& buffer, const std::vector<Pos>& match_positions, int pos, const std::unordered_map<std::string,int>&  aliases)>;
	using ConditionType = std::function<void(hb_buffer_t& buffer, std::vector<Pos> match_positions, int pos, std::unordered_map<std::string, int>  aliases)>;

	FSMDriver(OtLayout& layout);

	void executeFSM(StandaloneFSMSubtable& table, OT::hb_ot_apply_context_t* context);

private:
	OtLayout& layout;
	std::unordered_map<std::string, ActionType> actions;
	std::unordered_map<std::string, ActionType> conditions;
};


#endif
