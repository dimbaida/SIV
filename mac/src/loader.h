#pragma once

#import <Foundation/Foundation.h>

#include <stdbool.h>
#include <stddef.h>

#include "image.h"

// Current, next and previous image, plus the one still on screen while the
// current one loads.
#define LOADER_SLOTS 4

// Images with more bytes than this aren't uploaded in advance. Only tests
// change it.
extern size_t loader_upload_max;

// Stays valid for as long as it's held.
@interface SivLoaded : NSObject
@property(readonly) const struct image *img; // NULL if loading failed
@property(readonly) id texture; // nil if too large to hold in advance
@property(readonly) NSString *note; // see image_load(), can be nil
@property(readonly) NSString *err; // nil if img isn't NULL
@end

// Loads images on a thread of its own, which runs until the process ends. All
// methods must be called on the main thread.
//
// The same thread frees what isn't wanted any more, because that is slow. For
// this, let go of a result and its texture before calling want: without its
// path. Otherwise it's freed wherever it is released last.
@interface SivLoader : NSObject
// upload is called on the loader thread, and can return nil. done is called on
// the main thread whenever an image is finished. That image can already be
// dropped by then.
- (instancetype)initWithUpload:(id (^)(const struct image *img))upload
                          done:(void (^)(void))done;
// Most important first, at most LOADER_SLOTS. Everything else is dropped.
// Paths can be repeated, and are only the same if every character is. A dropped
// path that is wanted again is read again, also if the file has changed.
- (void)want:(NSArray<NSString *> *)paths;
- (SivLoaded *)get:(NSString *)path; // nil if not finished yet
@end
