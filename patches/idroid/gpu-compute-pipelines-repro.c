// SPDX-License-Identifier: GPL-3.0-or-later
// ARM's r44p1 (Mali-G615): vkCreateComputePipelines with a VkPipelineCreationFeedbackCreateInfo
// whose pipelineStageCreationFeedbackCount is 0 writes the stage's feedback through its null
// pointer. The shader is empty.
//
//   aarch64-linux-android33-clang gpu-compute-pipelines-repro.c -lvulkan -o repro
//   repro 1    a stage count of 1: "made"
//   repro 0    a count of 0, as valid: signal 11
#include <stdio.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

// OpEntryPoint GLCompute "main", LocalSize 1 1 1, returning at once.
static const uint32_t code[] = {
    0x07230203, 0x00010000, 0, 5, 0,
    0x00020011, 1,                        // OpCapability Shader
    0x0003000e, 0, 1,                     // OpMemoryModel Logical GLSL450
    0x0005000f, 5, 3, 0x6e69616d, 0,      // OpEntryPoint GLCompute %3 "main"
    0x00060010, 3, 17, 1, 1, 1,           // OpExecutionMode %3 LocalSize 1 1 1
    0x00020013, 1,                        // %1 = OpTypeVoid
    0x00030021, 2, 1,                     // %2 = OpTypeFunction %1
    0x00050036, 1, 3, 0, 2,               // %3 = OpFunction
    0x000200f8, 4, 0x000100fd, 0x00010038 // OpLabel, OpReturn, OpFunctionEnd
};

#define CHECK(call) \
    do { \
        VkResult r = (call); \
        if (r) { \
            printf("%s: %d\n", #call, r); \
            return 1; \
        } \
    } while (0)

int main(int argc, char **argv) {
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ii, NULL, &instance));
    uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(instance, &count, &physical);
    if (!count) return 1;
    float priority = 1;
    VkDeviceQueueCreateInfo queue = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
                                     .pQueuePriorities = &priority};
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
                             .pQueueCreateInfos = &queue};
    VkDevice device;
    CHECK(vkCreateDevice(physical, &di, NULL, &device));
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                   .codeSize = sizeof code, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(device, &mi, NULL, &module));
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(device, &li, NULL, &layout));

    VkPipelineCreationFeedback whole = {0}, stage = {0};
    VkPipelineCreationFeedbackCreateInfo feedback = {
        VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, .pPipelineCreationFeedback = &whole};
    if (argc > 1 && atoi(argv[1])) {
        feedback.pipelineStageCreationFeedbackCount = 1;
        feedback.pPipelineStageCreationFeedbacks = &stage;
    }
    VkComputePipelineCreateInfo ci = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .pNext = &feedback, .layout = layout,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, NULL, &pipeline));
    puts("made");
    return 0;
}
