// SPDX-License-Identifier: MIT
#include "../../src/justify/JustificationShaping.h"

#include <hb-ot.h>
#include <stdexcept>

using digitalkhatt::justify::runtime::hasShrinkFeatures;

// GSUB and GPOS share the same version 1.0 header and feature directory.
// A single feature without lookups is enough to test presence on the face.
static void addFeature(hb_face_t* face, hb_tag_t table, const char (&name)[5]) {
  char data[] = {
      0, 1, 0, 0, 0, 10, 0, 12, 0, 24,
      0, 0,                                              // ScriptList
      0, 1, name[0], name[1], name[2], name[3], 0, 8,   // FeatureList
      0, 0, 0, 0,                                        // Feature
      0, 0};                                             // LookupList
  auto* blob = hb_blob_create(data, sizeof(data), HB_MEMORY_MODE_DUPLICATE, nullptr, nullptr);
  const bool added = hb_face_builder_add_table(face, table, blob);
  hb_blob_destroy(blob);
  if (!added) throw std::runtime_error("Could not construct shrink feature fixture");
}

int main() {
  auto* ordinary = hb_face_builder_create();
  addFeature(ordinary, HB_OT_TAG_GSUB, "shr1");
  addFeature(ordinary, HB_OT_TAG_GPOS, "sk21");
  auto* substitutions = hb_face_builder_create();
  addFeature(substitutions, HB_OT_TAG_GSUB, "sk01");
  auto* positioning = hb_face_builder_create();
  addFeature(positioning, HB_OT_TAG_GSUB, "sk00");
  addFeature(positioning, HB_OT_TAG_GPOS, "sk20");

  for (int pass = 0; pass < 2; ++pass) {
    if (hasShrinkFeatures(ordinary)) throw std::runtime_error("Unexpected shrink search");
    if (!hasShrinkFeatures(substitutions)) throw std::runtime_error("Missed GSUB sk01");
    if (!hasShrinkFeatures(positioning)) throw std::runtime_error("Missed GPOS-only sk20");
  }
  hb_face_destroy(positioning);
  hb_face_destroy(substitutions);
  hb_face_destroy(ordinary);
}
