#pragma once

#import <Foundation/Foundation.h>

// Describes an image file, one "name  value" line per property. Only reads the
// headers, so it's fast and also works on files that can't be decoded. Can be
// called from any thread. Never nil.
NSString *info_read(NSString *path);
