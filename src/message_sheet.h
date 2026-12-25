#ifndef __MESSAGE_SHEET_H__
#define __MESSAGE_SHEET_H__

// The list of the last errors and warnings (MessageLog) over whatever is open.
// Built when it is opened, gone when it is closed. Call with the LVGL lock held.
void open_message_sheet();

#endif  // __MESSAGE_SHEET_H__
