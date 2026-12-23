#pragma once

#import <AppKit/AppKit.h>

// The cross of cursor_rects() as a system cursor, sharp at scale 1 and 2.
NSCursor *cursor_create(void);
// Nothing at all, for while the magnifier draws the cross.
NSCursor *cursor_create_empty(void);
