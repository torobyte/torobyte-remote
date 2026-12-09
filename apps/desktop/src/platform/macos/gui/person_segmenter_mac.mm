#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <Vision/Vision.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crossdesk {

// Native Apple Vision neural person segmentation (macOS 12+).
// Runs on Apple Neural Engine / GPU and returns a full-body [0.0..1.0] alpha mask.
bool SegmentPersonMaskMac(const uint8_t* rgb24, int width, int height,
                          std::vector<float>& out_mask) {
  if (!rgb24 || width <= 0 || height <= 0) return false;
  if (@available(macOS 12.0, *)) {
    @autoreleasepool {
      // Convert RGB24 to BGRA CVPixelBuffer for Vision.
      CVPixelBufferRef pixel_buffer = nullptr;
      NSDictionary* attrs = @{
        (id)kCVPixelBufferCGImageCompatibilityKey : @YES,
        (id)kCVPixelBufferCGBitmapContextCompatibilityKey : @YES,
      };
      CVReturn status = CVPixelBufferCreate(
          kCFAllocatorDefault, static_cast<size_t>(width), static_cast<size_t>(height),
          kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)attrs, &pixel_buffer);
      if (status != kCVReturnSuccess || !pixel_buffer) return false;

      CVPixelBufferLockBaseAddress(pixel_buffer, 0);
      uint8_t* dst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(pixel_buffer));
      const size_t dst_stride = CVPixelBufferGetBytesPerRow(pixel_buffer);
      for (int y = 0; y < height; ++y) {
        const uint8_t* srow = rgb24 + static_cast<size_t>(y) * static_cast<size_t>(width) * 3;
        uint8_t* drow = dst + static_cast<size_t>(y) * dst_stride;
        for (int x = 0; x < width; ++x) {
          drow[x * 4 + 0] = srow[x * 3 + 2];  // B
          drow[x * 4 + 1] = srow[x * 3 + 1];  // G
          drow[x * 4 + 2] = srow[x * 3 + 0];  // R
          drow[x * 4 + 3] = 255;              // A
        }
      }
      CVPixelBufferUnlockBaseAddress(pixel_buffer, 0);

      static VNSequenceRequestHandler* sequence_handler = nil;
      static VNGeneratePersonSegmentationRequest* request = nil;
      static dispatch_once_t once_token;
      dispatch_once(&once_token, ^{
        sequence_handler = [[VNSequenceRequestHandler alloc] init];
        request = [[VNGeneratePersonSegmentationRequest alloc] init];
        request.qualityLevel = VNGeneratePersonSegmentationRequestQualityLevelBalanced;
        request.outputPixelFormat = kCVPixelFormatType_OneComponent8;
      });

      NSError* error = nil;
      BOOL ok = [sequence_handler performRequests:@[ request ]
                                  onCVPixelBuffer:pixel_buffer
                                      orientation:kCGImagePropertyOrientationUp
                                            error:&error];
      CVPixelBufferRelease(pixel_buffer);
      if (!ok || error != nil) return false;

      VNPixelBufferObservation* obs =
          static_cast<VNPixelBufferObservation*>(request.results.firstObject);
      if (!obs || !obs.pixelBuffer) return false;

      CVPixelBufferRef mask_buf = obs.pixelBuffer;
      CVPixelBufferLockBaseAddress(mask_buf, kCVPixelBufferLock_ReadOnly);
      const size_t mw = CVPixelBufferGetWidth(mask_buf);
      const size_t mh = CVPixelBufferGetHeight(mask_buf);
      const size_t mstride = CVPixelBufferGetBytesPerRow(mask_buf);
      const uint8_t* mdata = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(mask_buf));
      if (!mdata || mw == 0 || mh == 0) {
        CVPixelBufferUnlockBaseAddress(mask_buf, kCVPixelBufferLock_ReadOnly);
        return false;
      }

      out_mask.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
      for (int y = 0; y < height; ++y) {
        const float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(mh) /
                             static_cast<float>(height) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(sy), 0, static_cast<int>(mh) - 1);
        const int y1 = std::min(y0 + 1, static_cast<int>(mh) - 1);
        const float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
        const uint8_t* r0 = mdata + static_cast<size_t>(y0) * mstride;
        const uint8_t* r1 = mdata + static_cast<size_t>(y1) * mstride;
        for (int x = 0; x < width; ++x) {
          const float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(mw) /
                               static_cast<float>(width) - 0.5f;
          const int x0 = std::clamp(static_cast<int>(sx), 0, static_cast<int>(mw) - 1);
          const int x1 = std::min(x0 + 1, static_cast<int>(mw) - 1);
          const float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);
          const float top = r0[x0] * (1.0f - fx) + r0[x1] * fx;
          const float bot = r1[x0] * (1.0f - fx) + r1[x1] * fx;
          out_mask[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)] =
              (top * (1.0f - fy) + bot * fy) / 255.0f;
        }
      }
      CVPixelBufferUnlockBaseAddress(mask_buf, kCVPixelBufferLock_ReadOnly);
      return true;
    }
  }
  return false;
}

}  // namespace crossdesk
