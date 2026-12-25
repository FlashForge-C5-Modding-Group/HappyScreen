#ifndef __PREVIEW_H__
#define __PREVIEW_H__

#include "lvgl/lvgl.h"

#include <string>

// The pictures of prints. They take 4 bytes a pixel once decoded, so one that is
// larger than its place is made as small as that right away, and kept like this.
namespace Preview {

// The PNG file in an image, as large as w x h allows, enlarged 2x at most.
void show(lv_obj_t *img, const std::string &path, int w, int h);
// the file an image shows, "" for none
std::string path(lv_obj_t *img);
// frees it in every size, or has it read again
void forget(const std::string &path);

}  // namespace Preview

#endif  // __PREVIEW_H__
