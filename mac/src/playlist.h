#pragma once

#import <Foundation/Foundation.h>

// All supported images in one folder, in the order Finder shows them by name.
@interface SivPlaylist : NSObject
@property(readonly) int count;
@property int pos;
// Replaces the contents with the folder of path, positioned at path. That file
// is always listed, so that opening it can show an error.
- (void)open:(NSString *)path; // absolute
// The entry at this offset from the current one, with the name as it is on
// disk, which can differ from the opened one in case and Unicode form.
- (NSString *)peek:(int)offset; // nil if there is none
@end
