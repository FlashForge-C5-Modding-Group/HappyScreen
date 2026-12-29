#ifndef __MMU_TOOLS_H__
#define __MMU_TOOLS_H__

#include "mmu_backend.h"

#include <string>
#include <vector>

// Vendor-neutral helpers for slots, filament colours and print file tools.

// "" for no colour, else uppercase "RRGGBB"; accepts "#rrggbb" and "NONE"
std::string mmu_normalise_hex(const std::string &colour);
// case-insensitive: vendors store "PETG" and "petg" alike
bool mmu_same_material(const std::string &a, const std::string &b);
// What a material prints as, without brand or finish: "PLA Basic", "PLA+" and
// "Generic PLA" are "PLA". Fibre fill and blends stay: "PETG-CF", "PC-ABS".
std::string mmu_material_family(const std::string &material);
bool mmu_same_family(const std::string &a, const std::string &b);

// The colours offered by name when setting a slot's filament
struct MmuColour {
  const char *name;
  const char *hex;
};
const std::vector<MmuColour> &mmu_colours();
// the nearest of them, "" if this is not a colour
std::string mmu_colour_name(const std::string &colour);

// CIE76 delta E between two colours, -1 if either is not one.
// Thresholds measured on the common filament presets:
//   shades of one colour stay under ~13, the next colour starts at ~32;
//   neighbours (blue/purple 65, brown/orange 74) stay under ~74,
//   unrelated colours (white/black 87, blue/yellow 140) start at ~87.
double mmu_colour_distance(const std::string &a, const std::string &b);
static const double MMU_COLOUR_MISMATCH = 30;  // not the same colour: warn

bool mmu_has_filament(const MmuSlot &slot);
// The other slots that go into the same head, through an adapter: multiplexing.
// None when the slot has a head to itself (direct feed), or there is one head only.
std::vector<size_t> mmu_sharing_head(const std::vector<MmuSlot> &slots, size_t idx);
// the slot whose map holds T<tool>, -1 if none
int mmu_slot_for_tool(const std::vector<MmuSlot> &slots, int tool);

// The slot to print each tool from, -1 for none. A tool stays where it is
// mapped when that slot holds its material and colour; the rest take the
// closest colour of the same material, on a head of their own where one has a
// colour that fits. share: several tools may draw from one slot.
std::vector<int> mmu_suggest_slots(const std::vector<MmuSlot> &slots,
                                   const std::vector<MmuFileTool> &tools, bool share);

// Tools a file uses (filament weight > 0) from its moonraker metadata response.
std::vector<MmuFileTool> mmu_file_tools(const json &metadata);

#endif // __MMU_TOOLS_H__
