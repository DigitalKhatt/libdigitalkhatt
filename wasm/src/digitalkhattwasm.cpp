/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#include "quranshaper.h"

using namespace emscripten;

EMSCRIPTEN_BINDINGS(digitalkhattwasm) {
  function("getInitializationStage", &getInitializationStage);

	enum_<LineType>("LineType")
		.value("Line", LineType::Line)
		.value("Sura", LineType::Sura)
		.value("Bism", LineType::Bism);

	value_object<GlyphLayoutInfo>("GlyphLayoutInfo")
		.field("advance", &GlyphLayoutInfo::advance)
		.field("x_offset", &GlyphLayoutInfo::x_offset)
		.field("y_offset", &GlyphLayoutInfo::y_offset)
		.field("x_advance", &GlyphLayoutInfo::x_advance)
		.field("y_advance", &GlyphLayoutInfo::y_advance)
		.field("codepoint", &GlyphLayoutInfo::codepoint)
		.field("cluster", &GlyphLayoutInfo::cluster)
		.field("lookup_index", &GlyphLayoutInfo::lookup_index)
		.field("subtable_index", &GlyphLayoutInfo::subtable_index)
		.field("lefttatweel",
			+[](const GlyphLayoutInfo& glyph) { return glyph.parameters.lefttatweel; },
			+[](GlyphLayoutInfo& glyph, double value) { glyph.parameters.lefttatweel = value; })
		.field("righttatweel",
			+[](const GlyphLayoutInfo& glyph) { return glyph.parameters.righttatweel; },
			+[](GlyphLayoutInfo& glyph, double value) { glyph.parameters.righttatweel = value; })
		.field("base_codepoint", &GlyphLayoutInfo::base_codepoint)
		.field("beginsajda", &GlyphLayoutInfo::beginsajda)
		.field("endsajda", &GlyphLayoutInfo::endsajda)
		.field("color", &GlyphLayoutInfo::color)
		;

	register_vector<GlyphLayoutInfo>("VectorGlyphLayoutInfo");
	register_vector<LineLayoutInfo>("VectorLineLayoutInfo");
	register_vector<digitalkhatt::TextString>("VectorString");
	register_vector<double>("VectorDouble");
	register_vector<int>("VectorInt");


	value_object<LineLayoutInfo>("LineLayoutInfo")
		.field("glyphs", &LineLayoutInfo::glyphs)
		.field("xstartposition", &LineLayoutInfo::xstartposition)
		.field("ystartposition", &LineLayoutInfo::ystartposition)
		.field("type", &LineLayoutInfo::type)
		.field("overfull", &LineLayoutInfo::overfull)
    .field("fontSize", &LineLayoutInfo::fontSize)
    .field("xscale", &LineLayoutInfo::xscale)
		;

  class_<PageResult>("PageResult")
    .property("page", &PageResult::page)
    .property("originalPage", &PageResult::originalPage);

  class_<OtLayoutMushaf>("OtLayoutMushaf")
    .constructor<>()
    .constructor<std::string>()
    .constructor<std::string, unsigned>()
    .function("executeMetapost", &OtLayoutMushaf::executeMetapost)
    .function("drawPathByName", &OtLayoutMushaf::drawPath)
    .function("shapeText", &OtLayoutMushaf::shapeText)
    .function("displayGlyph", &OtLayoutMushaf::displayGlyph)
    .function("trimAlternates", &OtLayoutMushaf::trimAlternates)
    .function("clearAlternates", &OtLayoutMushaf::clearAlternates)
    .function("shapeMushafPage", &OtLayoutMushaf::shapeMushafPage)
    .function("mushafPageWidth", &OtLayoutMushaf::mushafPageWidth)
    .function("scaleBy", &OtLayoutMushaf::scaleBy);

}
