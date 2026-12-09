#pragma once

// The name of the network Find Objects describes places with: ResNet18 on
// ImageNet, its weights rounded to half precision (the Python app's
// features.NETWORK; learn/trunk.h runs it). One name for the three places
// that write it, so they cannot drift apart:
//
//   - the training set's "trunk" attribute (raster/training_set.h);
//   - each image's mark (view/detection_update.h, image_mark), so a row
//     described by another network is cut again;
//   - the network itself (learn/trunk.h).
//
// The two apps share training sets and detectors, so this must stay the
// Python app's word for word.

namespace geolabeller {

inline constexpr const char* kNetwork = "resnet18-imagenet-fp16";

}  // namespace geolabeller
