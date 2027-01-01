# A worked declaration: one batch of unit motion

All files of a small example module, what each includes, and the declaration that they keep to. It is no part of the engine: it would pack the motion of units and hand it to the graphics card. A test makes these files from this page and checks them, so the example stays right.

The root is `src/moho/render/motion-upload/`. Include paths inside the module start there.

| File | Direct includes |
|---|---|
| `architecture.module` | — |
| `core/records/MotionBatch.h` | `<span>` |
| `core/packing/PackMotion.h` | `"core/records/MotionBatch.h"` |
| `core/packing/PackMotion.cpp` | `"core/packing/PackMotion.h"` |
| `ports/upload/MotionUpload.h` | `"core/records/MotionBatch.h"` |
| `application/upload/UploadMotion.h` | `"ports/upload/MotionUpload.h"` |
| `application/upload/UploadMotion.cpp` | `"application/upload/UploadMotion.h"`, `"core/packing/PackMotion.h"` |
| `adapters/vulkan/VulkanMotionUpload.h` | `"ports/upload/MotionUpload.h"` |
| `adapters/vulkan/VulkanMotionUpload.cpp` | `"adapters/vulkan/VulkanMotionUpload.h"`, `<vulkan/vulkan.h>` |
| `assembly/renderer/RendererMotionUpload.cpp` | `"adapters/vulkan/VulkanMotionUpload.h"`, `"application/upload/UploadMotion.h"` |

```text
module motion-upload
duty   Prepares and submits a batch of unit motion for drawing.

layer  core/records
duty   Describes motion batches.
avoid  vulkan direct3d windows
part   core/records
duty   Defines borrowed views of motion records.
public MotionBatch.h
header span

layer  core/packing
duty   Transforms motion records for upload.
avoid  vulkan direct3d windows
part   core/packing
duty   Packs the active rows into supplied storage.
public PackMotion.h
use    core/records

layer  ports
parts  apart
duty   States the contracts of the module.
avoid  vulkan direct3d windows
part   ports/upload
duty   Defines the contract for submitting a batch.
public MotionUpload.h
use    core/records

layer  application
duty   Runs the use cases of the module.
part   application/upload
duty   Orders capacity validation, packing and submission.
public UploadMotion.h
use    core/packing ports/upload

layer  adapters
parts  apart
duty   Submits batches on the available graphics interfaces.
part   adapters/vulkan
duty   Implements the upload port with Vulkan.
public VulkanMotionUpload.h
use    ports/upload
header vulkan/vulkan.h

layer  assembly
duty   Supplies the adapter to the upload operation.
part   assembly/renderer
duty   Wires the selected graphics implementation.
use    adapters/vulkan application/upload
```

[The rules and the words of a declaration](RULES.md) says what every word above means. The declaration covers the includes that are shown. Whether the packing is right, and whether the upload works, is for the tests of the module.
