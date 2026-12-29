#ifndef __SMALL_ICONS_H__
#define __SMALL_ICONS_H__

// Icons are kept larger than they are shown. LVGL makes them smaller each time it draws
// one, which takes several times as long as drawing it. With this they are drawn from a
// copy in the size they have, made when one is first seen.
namespace SmallIcons {
// For a display that the processor draws, once LVGL has it
void keep();
}  // namespace SmallIcons

#endif  // __SMALL_ICONS_H__
