/* Share one real draw between the offscreen byte check and Wayland presentation. */
static const uint32_t vert[] =
#include "vert.inc"
;
static const uint32_t frag[] =
#include "frag.inc"
;
static VkShaderModule shader(VkDevice device, const uint32_t *code, size_t size) {
    VkShaderModuleCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=size, .pCode=code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(device, &ci, NULL, &module));
    return module;
}

struct triangle {
    VkRenderPass pass;
    VkImageView views[4];
    VkFramebuffer targets[4];
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkRect2D rect;
    uint32_t count;
};
static void triangle_init(struct triangle *t, VkDevice device, uint32_t count, VkImage *images,
                          VkFormat format, uint32_t W, uint32_t H, VkImageLayout final) {
    if (count > 4) exit(1);
    VkAttachmentDescription color = {.format=format, .samples=VK_SAMPLE_COUNT_1_BIT,
        .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp=VK_ATTACHMENT_STORE_OP_STORE,
        .finalLayout=final};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount=1, .pColorAttachments=&ref};
    VkRenderPassCreateInfo rp = {.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount=1, .pAttachments=&color, .subpassCount=1, .pSubpasses=&sub};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(device, &rp, NULL, &pass));
    for (uint32_t i=0; i<count; ++i) {
        VkImageViewCreateInfo view_info = {.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image=images[i], .viewType=VK_IMAGE_VIEW_TYPE_2D, .format=format,
            .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
        CHECK(vkCreateImageView(device, &view_info, NULL, &t->views[i]));
        VkFramebufferCreateInfo fb = {.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass=pass, .attachmentCount=1, .pAttachments=&t->views[i], .width=W, .height=H, .layers=1};
        CHECK(vkCreateFramebuffer(device, &fb, NULL, &t->targets[i]));
    }
    VkPipelineLayoutCreateInfo lc = {.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(device, &lc, NULL, &layout));
    VkPipelineShaderStageCreateInfo stages[] = {
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage=VK_SHADER_STAGE_VERTEX_BIT,
         .module=shader(device, vert,sizeof(vert)), .pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage=VK_SHADER_STAGE_FRAGMENT_BIT,
         .module=shader(device, frag,sizeof(frag)), .pName="main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0,0,W,H,0,1};
    VkRect2D rect = {{0,0},{W,H}};
    VkPipelineViewportStateCreateInfo vp = {.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1, .pViewports=&viewport, .scissorCount=1, .pScissors=&rect};
    VkPipelineRasterizationStateCreateInfo rs = {.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .lineWidth=1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask=15};
    VkPipelineColorBlendStateCreateInfo cb = {.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1, .pAttachments=&blend};
    // ANGLE provides a non-null, unused state with uninitialized sType.
    // Neither shader uses tessellation, so the serializer must skip it.
    VkPipelineTessellationStateCreateInfo ignored = {0};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount=2, .pStages=stages, .pTessellationState=&ignored, .pVertexInputState=&vi, .pInputAssemblyState=&ia,
        .pViewportState=&vp, .pRasterizationState=&rs, .pMultisampleState=&ms, .pColorBlendState=&cb,
        .layout=layout, .renderPass=pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    for (int i=0; i<2; ++i) vkDestroyShaderModule(device, stages[i].module, NULL);
    t->pass = pass;
    t->pipeline = pipeline;
    t->layout = layout;
    t->rect = rect;
    t->count = count;
}
static void triangle_draw(const struct triangle *t, VkCommandBuffer cmd, uint32_t index) {
    VkClearValue blue = {.color.float32={0,0,1,1}};
    VkRenderPassBeginInfo render = {.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass=t->pass,
        .framebuffer=t->targets[index], .renderArea=t->rect, .clearValueCount=1, .pClearValues=&blue};
    vkCmdBeginRenderPass(cmd, &render, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t->pipeline);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
}
static void triangle_finish(const struct triangle *t, VkDevice device) {
    vkDestroyPipeline(device, t->pipeline, NULL);
    vkDestroyPipelineLayout(device, t->layout, NULL);
    for (uint32_t i=0; i<t->count; ++i) {
        vkDestroyFramebuffer(device, t->targets[i], NULL);
        vkDestroyImageView(device, t->views[i], NULL);
    }
    vkDestroyRenderPass(device, t->pass, NULL);
}
