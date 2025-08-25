# FILE: 03_VULKAN_RENDERING_NOTES.md
Dynamic rendering & layouts
- With VK_KHR_dynamic_rendering, attachments do **not** auto-transition. You must transition the swapchain image between `COLOR_ATTACHMENT_OPTIMAL` and `PRESENT_SRC_KHR` yourself every frame.  [ref1] [ref2]
- Vulkan’s best-practice notes recommend keeping images in safe layouts and minimizing unnecessary transitions.  [ref3]

Per-frame sync (frames-in-flight)
- Use per-frame fences (wait before reusing command buffers).
- Use per-frame semaphores: image-acquired, render-finished.
- Present wait semaphores should be per-swapchain-image or use VK_KHR_swapchain_maintenance1 with fences; SDK docs call out unsafe reuse issues flagged by validation since SDK 1.4.313.  [ref4]
- Tutorial guidance also recommends per-image semaphores.  [ref5]

Premultiplied alpha blending
- For billboard particles using premultiplied output: set color blend to `src = ONE`, `dst = ONE_MINUS_SRC_ALPHA` for both color and alpha. (Standard premultiplied config; avoids “chalky” over-add.)  [ref6] [ref7]

References:
- Dynamic rendering layout transitions discussion/examples.  [ref1] [ref2] [ref3]
- Swapchain semaphore reuse best-practice.  [ref4] [ref5]
- Blending discussion (premultiplied rationale).  [ref6] [ref7]
