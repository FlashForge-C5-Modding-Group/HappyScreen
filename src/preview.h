#ifndef __PREVIEW_H__
#define __PREVIEW_H__

#include "lvgl/lvgl.h"

#include <string>

// The pictures of prints. One gets the size of its place when it is read, and is
// kept like that: a larger one would take more memory, 4 bytes a pixel, and LVGL
// would enlarge a smaller one again each time it draws it.
namespace Preview {

// The PNG file in an image, as large as w x h allows, enlarged 2x at most.
void show(lv_obj_t *img, const std::string &path, int w, int h);
// the file an image shows, "" for none
std::string path(lv_obj_t *img);
// frees it in every size, or has it read again
void forget(const std::string &path);

}  // namespace Preview

#endif  // __PREVIEW_H__
