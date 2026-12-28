@echo off
rem -------------------------------------------------
rem Profile Vulkan BEST.bat - Optimized Vulkan profiling
rem -------------------------------------------------
rem This batch configures Vulkan with the best profiling
rem and performance gain settings.

rem 1. Set up validation layers for detailed profiling
set VK_LAYER_PATH=%VK_LAYER_PATH%;C:\VulkanSDK\1.0\Bin\ LunarG\validation_layers.d
set VK_INSTANCE_LAYERS=VK_LAYER_LUNARG_standard_validation

rem 2. Enable GPU-assisted validation (low overhead, high insight)
set VK_LAYER_ENABLES=VK_LAYER_LUNARG_gpu_assisted

rem 3. Enable debug utils for easier capture of metrics
set VK_EXT_DEBUG_UTILS=1

rem 4. Enable loader debug to see which layers are loaded
set VK_LOADER_DEBUG=all

rem 5. Enable full config debug for maximum diagnostic info
set VK_CONFIG_DEBUG=all

rem 6. Disable heavy validation and debug logs to save hardware and power
set VK_LAYER_DISABLE_VALIDATION=1
set VK_EXT_DEBUG_UTILS=0
set VK_LOADER_DEBUG=0
set VK_CONFIG_DEBUG=0


rem 7. Run your Vulkan application (replace with actual exe)
rem Example: start "" "MyVulkanApp.exe"

rem If you want to launch RenderDoc for frame capture, uncomment:
rem "C:\Program Files\RenderDoc\RenderDoc.exe" -c -o "%USERPROFILE%\profile_%DATE%_%TIME%.rdp" "MyVulkanApp.exe"

echo Vulkan profiling environment configured.
pause