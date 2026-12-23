#pragma once

#import <Foundation/Foundation.h>

// Describes an image file, one "name  value" line per property. Only reads the
// headers, so it also works on files that can't be decoded, and it's fast. Only
// damaged files can take seconds, such as a TIFF with very many directories or
// a PNG with gigabytes of zeros after it. Can be called from any thread. Never
// nil.
NSString *info_read(NSString *path);
