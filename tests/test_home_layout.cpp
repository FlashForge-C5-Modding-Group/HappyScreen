#include "../src/home_layout.h"

#include <cassert>
#include <iostream>

static HomeLayout make(const std::string &text) {
  HomeLayout layout({{"print", 4, 1, 2, 1}, {"nozzle", 1, 1}, {"bed", 1, 1}, {"fans", 1, 1}, {"light", 1, 1},
                     {"macros", 1, 1}, {"move", 4, 2, 3, 2}, {"temperatures", 4, 2, 3, 2}});
  assert(layout.parse(text));
  return layout;
}

int main() {
  {
    // an upright screen's page is two across and four down
    HomeLayout tall({{"print", 2, 1, 2, 1}, {"pad", 2, 4, 2, 3}, {"a", 1, 1}, {"b", 1, 1}}, 2, 4);
    assert(tall.parse("print@0,0 a@0,1 b@1,3 | pad"));
    assert(tall.free_cells(0).size() == 4 && tall.free_cells(1).empty());
    assert(tall.move("a", 0, {1, 2}) && !tall.move("a", 0, {2, 0}) && !tall.resize("print", 3, 1));
    // a wide screen's arrangement still finds places for all of it
    assert(tall.parse("print:3x1@0,0 a@3,0 b@3,1 | pad:4x2@0,0"));
    assert(tall.contains("print") && tall.contains("a") && tall.contains("b") && tall.contains("pad"));
  }

  // without places, each takes the first that is free
  auto layout = make("print nozzle bed | temperatures | move");
  assert(layout.text() == "print@0,0 nozzle@0,1 bed@1,1 | temperatures@0,0 | move@0,0");
  const auto free = layout.free_cells(0);
  assert(free.size() == 2 && free[0].col == 2 && free[0].row == 1 && free[1].col == 3);
  // and what is saved comes back the same, gaps included
  const std::string gaps = "print:3x1@1,0 bed@3,1 nozzle@0,1";
  assert(make(gaps).text() == gaps);

  // nothing else moves when one is removed, resized or added
  layout = make("print nozzle bed fans light");
  layout.remove("nozzle");
  assert(layout.text() == "print@0,0 bed@1,1 fans@2,1 light@3,1");
  assert(layout.resize("print", 3, 1));
  assert(layout.text() == "print:3x1@0,0 bed@1,1 fans@2,1 light@3,1");
  assert(layout.add(0, "macros", {3, 0}));
  assert(layout.text() == "print:3x1@0,0 bed@1,1 fans@2,1 light@3,1 macros@3,0");
  assert(layout.move("bed", 0, {0, 1}) && layout.free_cells(0).size() == 1 && layout.free_cells(0)[0].col == 1);

  // what is in the way stops it, and nothing changes
  const auto before = layout.text();
  assert(!layout.resize("print", 4, 1) && !layout.resize("print", 3, 2) && !layout.resize("print", 1, 1));
  assert(!layout.resize("light", 2, 1) && !layout.resize("light", 1, 0) && !layout.resize("gone", 1, 1));
  assert(!layout.move("light", 0, {0, 0}) && !layout.move("print", 0, {2, 0}) && !layout.move("light", 5, {0, 0}));
  assert(!layout.can_resize("print", 4, 1) && layout.can_resize("bed", 2, 1));
  assert(!layout.add(0, "bed") && !layout.add(0, "gone") && !layout.add(4, "nozzle") && !layout.can_add(0, "move"));
  assert(layout.text() == before);

  // swapping: places first, sizes too where that is the only way
  layout = make("print nozzle bed | move");
  assert(layout.swap("nozzle", "bed") && layout.text() == "print@0,0 bed@0,1 nozzle@1,1 | move@0,0");
  assert(!layout.swap("nozzle", "move") && !layout.swap("print", "nozzle"));
  layout = make("print:2x1@0,0 bed:2x2@2,0");
  assert(layout.swap("print", "bed"));
  assert(layout.item("bed")->col == 0 && layout.item("print")->col == 2);

  // dragged: into a free place, or over another widget, which it swaps with
  layout = make("nozzle@0,0 bed:2x1@1,0 fans@3,1");
  assert(layout.drag("nozzle", 0, {0, 1}, {0, 1}) && layout.text() == "bed:2x1@1,0 fans@3,1 nozzle@0,1");
  assert(layout.drag("nozzle", 0, {3, 1}, {3, 1}) && layout.item("nozzle")->col == 3 && layout.item("fans")->col == 0);
  // the wider one half over its own old place, and over one it cannot swap with
  assert(layout.drag("bed", 0, {0, 0}, {1, 0}) && layout.item("bed")->col == 0);
  layout = make("print:3x1@0,0 nozzle@0,1 bed@1,1");
  const auto blocked = layout.text();
  assert(!layout.drag("print", 0, {0, 1}, {0, 1}) && !layout.drag("print", 0, {1, 1}, {3, 1}));
  assert(layout.text() == blocked);

  // onto another page; a place without room for the usual size takes the least
  layout = make("nozzle:1x2 | bed");
  assert(layout.move("nozzle", 1, {3, 0}) && layout.text() == "bed@0,0 nozzle:1x2@3,0");
  layout = make("nozzle:1x2 | bed");
  assert(layout.add(0, "move", {1, 0}) && layout.item("move")->cols == 3 && layout.item("nozzle")->col == 0);
  // a widget too big from the tapped cell goes where it does fit
  layout = make("nozzle@0,0");
  assert(layout.add(0, "print", {3, 1}) && layout.item("print")->row == 1 && layout.item("print")->col == 0);

  // unknown and repeated widgets are left out, sizes and places that make no
  // sense ignored, empty pages dropped
  assert(make(" nozzle  gone nozzle move | | nozzle | bed").text() ==
         "nozzle@0,0 move:3x2@1,0 | bed@0,0");  // as small as it fits
  assert(make("print:9x9 nozzle:0x1 bed:x@7,7 fans:@").text() == "print@0,0 nozzle@0,1 bed@1,1 fans@2,1");
  assert(make("nozzle@0,0 bed@0,0").text() == "nozzle@0,0 bed@1,0");
  layout = make("nozzle");
  assert(!layout.parse(" | gone ") && !layout.parse("") && layout.text() == "nozzle@0,0");

  assert(!layout.remove_page(0) && layout.add_page() && layout.remove_page(0) && !layout.contains("nozzle"));
  while (layout.add_page()) {
  }
  assert(layout.pages().size() == HomeLayout::MAX_PAGES);
  std::cout << "Home layout tests passed" << std::endl;
}
