#pragma once
#include "clipboard.h"
#import <Foundation/Foundation.h>

namespace zeph::macImage {
std::optional<Clip> pixels(NSData *bytes);
NSData *png(const Clip &clip);
} // namespace zeph::macImage
