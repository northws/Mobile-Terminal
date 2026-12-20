#!/usr/bin/env python3
"""Generate matching core Vulkan marshallers from the pinned Mesa registry.

Both sides use little-endian LP64. Only plain values cross verbatim. Nested
pointers are serialized in declaration order and rebuilt in a bounded arena.
The server replaces every handle with a typed, connection-local object.
"""
from pathlib import Path
import sys
import xml.etree.ElementTree as ET

xml = ET.parse(sys.argv[1])
types = {n.findtext('name', n.get('name')): n for n in xml.findall('types/type')}
commands = {n.findtext('proto/name'): n for n in xml.findall('commands/command')}
api = [n.get('name') for n in xml.findall('./feature[@number="1.0"]/require/command')]
api += ['vkBindBufferMemory2', 'vkBindImageMemory2', 'vkTrimCommandPool', 'vkGetDescriptorSetLayoutSupport']
# Append only: existing guest disks use the original numeric opcodes.
api += ['vkCmdSetDeviceMask', 'vkCmdDispatchBase', 'vkGetDeviceGroupPeerMemoryFeatures',
        'vkCreateSamplerYcbcrConversion', 'vkDestroySamplerYcbcrConversion']
# Keep the 1.0/1.1 opcode list and type definitions stable for existing
# images. Only use the newer pinned registry for the additional commands.
registry = ET.parse(sys.argv[3])
for parent in registry.iter():
    for item in list(parent):
        if 'vulkan' not in item.get('api', 'vulkan').split(','):
            parent.remove(item)
for node in registry.findall('types/type'):
    types.setdefault(node.findtext('name', node.get('name')), node)
# Freeze opcode order independently of XML section order. Only commands
# whose parameter graphs are supported by this serializer are included.
modern = ['vk' + n for n in """
ResetQueryPool GetSemaphoreCounterValue WaitSemaphores
SignalSemaphore CmdDrawIndirectCount CmdDrawIndexedIndirectCount
CreateRenderPass2 CmdBeginRenderPass2 CmdNextSubpass2
CmdEndRenderPass2 CmdPipelineBarrier2 CmdWriteTimestamp2
QueueSubmit2 CmdCopyBuffer2 CmdCopyImage2
CmdCopyBufferToImage2 CmdCopyImageToBuffer2 CmdSetEvent2
CmdResetEvent2 CmdWaitEvents2 CmdBlitImage2
CmdResolveImage2 CmdBeginRendering CmdEndRendering
CmdSetCullMode CmdSetFrontFace CmdSetPrimitiveTopology
CmdSetViewportWithCount CmdSetScissorWithCount CmdBindVertexBuffers2
CmdSetDepthTestEnable CmdSetDepthWriteEnable CmdSetDepthCompareOp
CmdSetDepthBoundsTestEnable CmdSetStencilTestEnable CmdSetStencilOp
CmdSetRasterizerDiscardEnable CmdSetDepthBiasEnable CmdSetPrimitiveRestartEnable
CmdPushDescriptorSet CmdBindDescriptorSets2 CmdPushConstants2
CmdPushDescriptorSet2 CmdSetLineStipple CmdBindIndexBuffer2
GetRenderingAreaGranularity CmdSetRenderingAttachmentLocations CmdSetRenderingInputAttachmentIndices
GetDeviceBufferMemoryRequirements GetDeviceImageMemoryRequirements
GetDeviceImageSparseMemoryRequirements GetDeviceImageSubresourceLayout
GetImageSubresourceLayout2 GetPhysicalDeviceToolProperties
CopyImageToImage TransitionImageLayout
GetBufferDeviceAddress GetBufferOpaqueCaptureAddress GetDeviceMemoryOpaqueCaptureAddress
CmdBindTransformFeedbackBuffersEXT CmdBeginTransformFeedbackEXT CmdEndTransformFeedbackEXT
CmdBeginQueryIndexedEXT CmdEndQueryIndexedEXT CmdDrawIndirectByteCountEXT
CmdBeginConditionalRenderingEXT CmdEndConditionalRenderingEXT
""".split()]
desktop_commands = set(modern[modern.index('vkCmdBindTransformFeedbackBuffersEXT'):])
for node in registry.findall('commands/command'):
    if node.findtext('proto/name') in modern:
        commands[node.findtext('proto/name')] = node
api.extend(modern)
local_modern = ['vkCopyMemoryToImage', 'vkCopyImageToMemory',
                'vkCreatePrivateDataSlot', 'vkDestroyPrivateDataSlot', 'vkSetPrivateData', 'vkGetPrivateData',
                'vkCmdPushDescriptorSetWithTemplate', 'vkCmdPushDescriptorSetWithTemplate2']
handles = sorted(t for t, n in types.items() if n.get('category') == 'handle')
custom = {'vkGetInstanceProcAddr', 'vkGetDeviceProcAddr', 'vkMapMemory', 'vkUnmapMemory',
          'vkEnumerateInstanceExtensionProperties', 'vkEnumerateDeviceExtensionProperties',
          'vkEnumerateInstanceLayerProperties', 'vkEnumerateDeviceLayerProperties'}


def typename(p):
    return p.findtext('type')


def name(p):
    return p.findtext('name')


def declaration(p):
    return (p.text or '') + typename(p) + (p.find('type').tail or '') + name(p) + (p.find('name').tail or '')


def pointer(p):
    return '*' in declaration(p) or '[' in declaration(p)


def dispatch(t):
    return types[t].findtext('type') == 'VK_DEFINE_HANDLE'


def count(p, prefix=''):
    n = p.get('len', '')
    if name(p) == 'pCode':
        return f'{prefix}codeSize / 4'
    if name(p) == 'pSampleMask':
        return f'((uint64_t){prefix}rasterizationSamples + 31) / 32'
    if name(p) == 'blendConstants':
        return '4'
    if not n:
        return '1'
    if not prefix and n.startswith('p') and '->' not in n:
        return f'*{n}'
    return prefix + n


def active(n):
    # The unused descriptor arrays are undefined, even if their addresses happen to be nonzero.
    return {'pImageInfo': 'v->descriptorType <= 3 || v->descriptorType == 10',
            'pBufferInfo': 'v->descriptorType >= 6 && v->descriptorType <= 9',
            'pTexelBufferView': 'v->descriptorType == 4 || v->descriptorType == 5',
            'pImmutableSamplers': 'v->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER || v->descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'}.get(n)


def proc_scopes():
    # Device lookup must reject instance/physical-device commands and disabled
    # extensions. Use command prototypes and versions, not name prefixes.
    defs = {c.findtext('proto/name', c.get('name')): c for c in registry.findall('commands/command')}
    def owner(cmd):
        node = defs[cmd]
        if node.get('alias'):
            node = defs[node.get('alias')]
        return node.findtext('param/type')
    device = ('VkDevice', 'VkQueue', 'VkCommandBuffer')
    extensions = ['VK_KHR_swapchain', 'VK_KHR_create_renderpass2', 'VK_KHR_dynamic_rendering', 'VK_KHR_bind_memory2', 'VK_KHR_get_memory_requirements2',
                  'VK_KHR_maintenance1', 'VK_KHR_maintenance3', 'VK_KHR_maintenance5',
                  'VK_KHR_descriptor_update_template', 'VK_KHR_external_memory_fd', 'VK_KHR_external_semaphore_fd',
                  'VK_EXT_private_data', 'VK_KHR_synchronization2', 'VK_KHR_timeline_semaphore', 'VK_KHR_external_fence_fd',
                  'VK_EXT_transform_feedback', 'VK_EXT_conditional_rendering', 'VK_EXT_line_rasterization', 'VK_KHR_draw_indirect_count']
    entries = {}
    for group in registry.findall('feature'):
        version = group.get('number').replace('.', '_')
        for c in group.findall('require/command'):
            cmd = c.get('name')
            if owner(cmd) in device:
                entries[cmd] = f'VK_API_VERSION_{version}, 0'
    for i, ext in enumerate(extensions):
        for c in registry.findall(f'extensions/extension[@name="{ext}"]/require/command'):
            cmd = c.get('name')
            if owner(cmd) in device:
                entries[cmd] = f'0, {1<<i}'
    for cmd in defs:
        if owner(cmd) == 'VkPhysicalDevice':
            entries[cmd] = '0, 0'
    text = ['static const char *const device_extensions[] = {']
    text.extend(f'    "{e}",' for e in extensions)
    text.append('};\nstatic const struct proc_scope proc_scopes[] = {')
    text.extend(f'    {{"{k}", {v}}},' for k,v in sorted(entries.items()))
    return '\n'.join([*text, '};\n'])


def validate_features():
    # Compare only declared VkBool32 fields, never padding or application pointers.
    checks = []
    for version in (12, 13, 14):
        t = types[f'VkPhysicalDeviceVulkan{version}Features']
        for p in t.findall('member'):
            if typename(p) == 'VkBool32':
                field = f'v{version}.{name(p)}'
                checks.append(f'    if (requested.{field} && !supported.{field}) return false;')
    return '\n'.join(['static bool valid_features14(struct feature14 requested) {',
                      '    struct feature14 supported = filter_features14(&requested);',
                      *checks, '    return true;', '}\n'])


def promoted_properties():
    # Match fixed-size standalone properties to the aggregate by field name
    # and type. Variable-length layout arrays have separate capacity rules.
    body = ['static void fill_promoted_properties(void *chain, const struct property14 *props) {']
    for v in (12, 13, 14):
        fields = {name(m): typename(m) for m in types[f'VkPhysicalDeviceVulkan{v}Properties'].findall('member')}
        for node in registry.findall(f'./feature[@number="1.{v % 10}"]/require/type'):
            t = node.get('name')
            if not t.startswith('VkPhysicalDevice') or not t.endswith('Properties') or t.startswith('VkPhysicalDeviceVulkan1'):
                continue
            members = types[t].findall('member')
            if len(members) <= 2 or any('*' in declaration(m) or fields.get(name(m)) != typename(m) for m in members[2:]):
                continue
            stype = members[0].get('values')
            body.append(f'    if (find_next(chain, {stype})) {{ {t} p = {{.sType={stype}}};')
            for m in members[2:]:
                field = name(m)
                body.append(f'        _Static_assert(sizeof(p.{field}) == sizeof(props->v{v}.{field}), "property size");')
                body.append(f'        memcpy(&p.{field}, &props->v{v}.{field}, sizeof(p.{field}));')
            body.append('        fill_chain(chain, &p, sizeof(p)); }')
    return '\n'.join([*body, '}\n'])


def promoted_features():
    # Only structures promoted to core. Match field names and VkBool32 types
    # from vk.xml, then use the same filter as aggregate device creation.
    read, write = [], []
    for v in (12, 13, 14):
        fields = {name(m) for m in types[f'VkPhysicalDeviceVulkan{v}Features'].findall('member')
                  if typename(m) == 'VkBool32'}
        for node in registry.findall(f'./feature[@number="1.{v % 10}"]/require/type'):
            t = node.get('name')
            if not t.startswith('VkPhysicalDevice') or not t.endswith('Features') or t.startswith('VkPhysicalDeviceVulkan1'):
                continue
            members = types[t].findall('member')
            if not members or any(typename(m) != 'VkBool32' or name(m) not in fields for m in members[2:]):
                continue
            stype = members[0].get('values')
            read.append(f'    {{ const {t} *p = find_next(chain, {stype}); if (p) {{')
            write.append(f'    {{ {t} p = {{.sType={stype}}};')
            for m in members[2:]:
                field = name(m)
                read.append(f'        f->v{v}.{field} = p->{field};')
                write.append(f'        p.{field} = f->v{v}.{field};')
            read.append('    }}')
            write.append('        fill_chain(chain, &p, sizeof(p)); }')
    assert len(read) > 30 and any('timelineSemaphore' in line for line in read)
    return '\n'.join(['static void unpack_promoted(struct feature14 *f, const void *chain) {', *read, '}',
                      'static void fill_promoted(void *chain, const struct feature14 *f) {', *write, '}\n'])


class Generator:
    def __init__(self, host):
        self.host = host
        self.structs = {}
        self.calls = []

    def translate(self, t, var, size):
        if t in handles:
            return f'objects((void *)({var}), {size}, T_{t}, {int(dispatch(t))});'
        if t in types and types[t].get('category') == 'struct':
            if t not in self.structs:
                self.write_struct(t)
            if self.structs[t]:
                return f'for (size_t i=0; i<({size}); ++i) x_{t}(({t} *)({var}) + i);'
        return ''

    def field(self, p, prefix=''):
        t, n = typename(p), name(p)
        v = prefix + n
        if n == 'basePipelineHandle' and not self.host:
            return 'if (!(v->flags & VK_PIPELINE_CREATE_DERIVATIVE_BIT)) v->basePipelineHandle = VK_NULL_HANDLE;'
        if not pointer(p):
            return self.translate(t, '&' + v, '1')
        if n == 'pNext' or t == 'VkAllocationCallbacks':
            return f'{v} = NULL;'
        if n in ('ppEnabledLayerNames', 'ppEnabledExtensionNames'):
            totals = 'enabledLayerCount' if 'Layer' in n else 'enabledExtensionCount'
            return f'v->{totals} = 0; {v} = NULL;'
        if t == 'char':
            return f'string_field(&{v});'
        size = count(p, prefix)
        inner = self.translate(t, v, 'amount')
        unit = '1' if t == 'void' else f'sizeof({t})'
        cond = active(n) if prefix else None
        if cond and not self.host:
            cond = f'({cond}) && {v}'
        else:
            cond = v
        data = f'pull(bytes)' if self.host else f'push({v}, bytes)'
        set_data = f'{v} = {data};'
        if n == 'pImageInfo' and t == 'VkDescriptorImageInfo':
            # Only SAMPLER and COMBINED_IMAGE_SAMPLER consume a sampler ID.
            # Ignore undefined descriptor fields before looking up any IDs.
            set_data += '''
            for (size_t i=0; i<amount; ++i) {
                VkDescriptorImageInfo *image = (VkDescriptorImageInfo *)v->pImageInfo+i;
                if (v->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
                    image->imageView = VK_NULL_HANDLE;
                    image->imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                } else if (v->descriptorType != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
                    image->sampler = VK_NULL_HANDLE;
                }
            }'''
        if self.host and not prefix and n in ('pCommandBuffers', 'pDescriptorSets') and self.free_list:
            set_data += f' freed = memcpy(alloc_zero(bytes), {v}, bytes);'
        if self.host and n == 'pFences' and self.reset_fences:
            set_data += f' reset_ids = memcpy(alloc_zero(bytes), {v}, bytes);'
        if self.host and n == 'pAllocateInfo' and self.pool_field:
            set_data += f' parent = (uintptr_t){v}->{self.pool_field};'
        if not self.host and prefix:
            inner += f' {v} = NULL;'
        if self.host:
            cond = 'false'
        # An absent optional array (e.g. pImmutableSamplers) consumes no packet
        # bytes, even when the binding declares millions of descriptors.
        return f'''{{
        if (present(!!({cond}))) {{
            size_t amount = {size};
            size_t bytes = checked_size(amount, {unit});
            {set_data} {inner}
        }}
        {f'else {v} = NULL;' if self.host else ''}
    }}'''

    def write_struct(self, t):
        body = []
        if t == 'VkFramebufferCreateInfo' and not self.host:
            body.append('if (v->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) v->pAttachments = NULL;')
        if t == 'VkWriteDescriptorSet' and not self.host:
            body.append('const void *chain = v->pNext;')
        if not self.host and t == 'VkGraphicsPipelineCreateInfo':
            # Without a tessellation stage this field is ignored. ANGLE can
            # leave the pointed-to structure uninitialized, including sType.
            body += ['bool tess = false;',
                     'for (uint32_t i=0; i<v->stageCount; ++i) tess |= !!(v->pStages[i].stage & (VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT));',
                     'if (!tess) v->pTessellationState = NULL;']
        for p in types[t].findall('member'):
            if name(p) == 'sType' and self.host and p.get('values'):
                body.append(f'if (v->sType != {p.get("values")}) fail();')
            # No host swapchain exists. Keep the private images in GENERAL
            # whenever the guest names the WSI-only presentation layout.
            if not self.host and typename(p) == 'VkImageLayout':
                body.append(f'if (v->{name(p)} == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) v->{name(p)} = VK_IMAGE_LAYOUT_GENERAL;')
            if t == 'VkApplicationInfo' and name(p) == 'apiVersion':
                body.append('v->apiVersion = active_api;' if self.host else 'v->apiVersion = guest_api();')
            if t == 'VkShaderModuleCreateInfo' and name(p) == 'codeSize':
                body.append('if (!v->codeSize || (v->codeSize & 3)) fail();')
            if '[' in declaration(p):
                assert typename(p) not in handles
                continue
            field = self.field(p, 'v->')
            if field:
                body.append(field)
        if t == 'VkWriteDescriptorSet':
            body.append('receive_inline_write(v);' if self.host else 'send_inline_write(v, chain);')
        self.structs[t] = ('static void x_' + t + '(' + t + ' *v) {\n    ' + '\n    '.join(body) + '\n}\n') if body else ''

    def command(self, op, cmd):
        node = commands[cmd]
        params = node.findall('param')
        ret = node.findtext('proto/type')
        result = ret != 'void'
        address = ret in ('VkDeviceAddress','uint64_t')
        assert address or ret in ('VkResult','void')
        args = ', '.join(name(p) for p in params)
        proto = ', '.join(declaration(p) for p in params)
        out = []
        pre, post = [], []
        self.pool_field = {'vkAllocateCommandBuffers': 'commandPool',
                           'vkAllocateDescriptorSets': 'descriptorPool'}.get(cmd)
        self.free_list = cmd in ('vkFreeCommandBuffers', 'vkFreeDescriptorSets')
        self.reset_fences = cmd == 'vkResetFences'
        if self.host and self.reset_fences:
            pre.append('uintptr_t *reset_ids = NULL;')
            post.append('if (!result && reset_ids) for (uint32_t i=0; i<fenceCount; ++i) lookup(reset_ids[i],T_VkFence)->temporary_fence=false;')
        if self.host and self.pool_field:
            pre.append('uintptr_t parent = 0;')
        if self.host and self.free_list:
            pre.append('uintptr_t *freed = NULL;')
            post.append('if (!result) forget_list(freed, descriptorSetCount, parent);' if result else
                        'forget_list(freed, commandBufferCount, parent);')
        for p in params:
            t, n = typename(p), name(p)
            if self.host:
                pre.append(f'{t} {"*" if pointer(p) else ""}{n} = {{0}};')
            if t == 'VkAllocationCallbacks':
                continue
            if not pointer(p):
                pre.append(f'input(&{n}, sizeof({n}));')
                if self.host and ((n in ('descriptorPool', 'commandPool') and self.free_list) or
                                  (cmd == 'vkResetDescriptorPool' and n == 'descriptorPool') or
                                  (cmd == 'vkEnumeratePhysicalDevices' and n == 'instance')):
                    pre.append(f'uintptr_t parent = (uintptr_t){n};')
                    if cmd == 'vkResetDescriptorPool':
                        post.append('if (!result) forget_children(parent);')
                if self.host and p is params[0] and t in ('VkDevice','VkCommandBuffer','VkQueue','VkInstance','VkPhysicalDevice'):
                    pre.append(f'struct object *owner_dispatch = dispatch_owner((uintptr_t){n}, T_{t});')
                if self.host and address and n == 'device':
                    pre.append(f'device_addresses((uintptr_t)device, {int(cmd != "vkGetBufferDeviceAddress")});')
                if self.host and cmd in ('vkCreateSemaphore', 'vkCreateFence') and n == 'device':
                    pre.append('struct object *sem_device=lookup((uintptr_t)device,T_VkDevice);')
                if self.host and cmd == 'vkGetDeviceQueue' and n == 'device':
                    pre.append('uintptr_t queue_device = (uintptr_t)device;')
                    post.append('register_queue(queue_device, *pQueue, queueFamilyIndex);')
                if t in handles and not self.host:
                    pre[-1] = f'send_object((uintptr_t){n}, {int(dispatch(t))});'
                    continue
                if t in handles and (cmd == 'vkFreeMemory' or cmd.startswith('vkDestroy')) and p is params[-2]:
                    pre.append(f'uintptr_t old_{n} = (uintptr_t){n};')
                    post.append(f'forget(old_{n});')
            elif 'const' not in declaration(p):
                amount = count(p)
                if amount.startswith('*') and not self.host:
                    amount = 'capacity'
                unit = '1' if t == 'void' else f'sizeof({t})'
                header_output = t in ('VkSubresourceLayout2', 'VkMemoryRequirements2',
                                      'VkSparseImageMemoryRequirements2', 'VkPhysicalDeviceToolProperties')
                if self.host or (cmd != 'vkGetDescriptorSetLayoutSupport' and not header_output):
                    pre.append(f'size_t bytes_{n} = checked_size({amount}, {unit});')
                if self.host:
                    pre.append(f'if (present(false)) {n} = alloc_zero(bytes_{n});')
                    if not amount.startswith('*'):
                        pre.append(f'if (!{n}) fail();')
                else:
                    pre.append(f'present({n} != NULL);')
                if n.endswith('Count') or n == 'pDataSize':
                    pre.append(f'if (!{n}) fail();')
                    if self.host:
                        pre.append(f'input({n}, sizeof(*{n}));')
                    else:
                        array = name(params[-1])
                        pre.append(f'{t} capacity = {array} ? *{n} : 0; input(&capacity, sizeof(capacity));')
                if header_output:
                    # Send only returned contents. The application's sType, pNext
                    # and array elements beyond the reported count stay intact.
                    first = name(types[t].findall('member')[2])
                    if self.host:
                        stype = types[t].find('member').get('values')
                        pre.append(f'if ({n}) for (size_t i=0; i<{amount}; ++i) {n}[i].sType = {stype};')
                    actual = count(p)
                    if actual.startswith('*'):
                        limit = f'bytes_{n}/sizeof(*{n})' if self.host else 'capacity'
                        out.append(f'if ({n} && {actual} > {limit}) fail();')
                    out.append(f'if ({n}) for (size_t i=0; i<{actual}; ++i) output(&{n}[i].{first}, sizeof({t})-offsetof({t}, {first}));')
                    if t == 'VkMemoryRequirements2':
                        if self.host:
                            pre += ['VkMemoryDedicatedRequirements dedicated = {.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};',
                                    'pMemoryRequirements->pNext = &dedicated;']
                            out.append('output(&dedicated, sizeof(dedicated));')
                        else:
                            out.append('fill_chain(pMemoryRequirements->pNext, pull(sizeof(VkMemoryDedicatedRequirements)), sizeof(VkMemoryDedicatedRequirements));')
                elif self.host and t == 'VkDeviceMemory':
                    out.append('output_memory(result ? VK_NULL_HANDLE : *pMemory, pAllocateInfo->allocationSize);')
                elif self.host and (self.pool_field or cmd == 'vkEnumeratePhysicalDevices') and t in handles:
                    out.append(f'if ({n}) output_children({n}, bytes_{n}/8, T_{t}, parent);')
                elif t in handles:
                    out.append(f'if ({n}) output_objects({n}, bytes_{n}/8, T_{t}, {int(dispatch(t))});')
                else:
                    out.append(f'if ({n}) output({n}, bytes_{n});')
                continue
            # The normal serializer replaces pCreateInfo with its flattened
            # wire copy. Read optional extension trailers from the original.
            if not self.host and n == 'pCreateInfo' and cmd in ('vkCreateImage', 'vkCreateSampler', 'vkCreateImageView', 'vkCreateRenderPass'):
                pre.append('const void *chain = pCreateInfo->pNext;')
            if not self.host and n == 'pCreateInfos' and cmd == 'vkCreateGraphicsPipelines':
                pre.append('const VkGraphicsPipelineCreateInfo *original = pCreateInfos;')
            pre.append(self.field(p))
        if cmd == 'vkCreateFence' and not self.host:
            pre.append('if (exportable) input(&exportable,4);')
        if cmd in ('vkCreateSemaphore', 'vkQueueSubmit', 'vkCreateGraphicsPipelines',
                   'vkCreateDescriptorSetLayout', 'vkGetDescriptorSetLayoutSupport', 'vkAllocateDescriptorSets'):
            tag, value, count_ = {
                'vkCreateDescriptorSetLayout': ('binding_flags', 'pCreateInfo', '1'),
                'vkGetDescriptorSetLayoutSupport': ('binding_flags', 'pCreateInfo', '1'),
                'vkAllocateDescriptorSets': ('descriptor_counts', 'pAllocateInfo', '1'),
                'vkCreateSemaphore': ('semaphore', 'pCreateInfo', '1'),
                'vkCreateGraphicsPipelines': ('rendering', 'pCreateInfos', 'createInfoCount'),
                'vkQueueSubmit': ('timeline', 'pSubmits', 'submitCount'),
            }[cmd]
            if self.host:
                pre.append(f'if (active_api >= VK_API_VERSION_1_2) receive_{tag}({value}, {count_});')
            else:
                pre.insert(0, f'const __typeof__(*{value}) *source_info = {value};')
                pre.append(f'if (guest_api() >= VK_API_VERSION_1_2) send_{tag}(source_info, {count_});')
        if cmd == 'vkCreateDevice':
            if self.host:
                pre += ['struct shader_features chain = shader_chain();', 'struct features_11 extra = {0};', 'struct driver_extensions ext = {0};', 'enable_shader_features(&ext, pCreateInfo, &chain, &extra);']
            else:
                pre.append('if (bits || guest_api() >= VK_API_VERSION_1_2) input(&bits, sizeof(bits));')
                pre.append('if (guest_api() >= VK_API_VERSION_1_2) input(&requested, sizeof(requested));')
                pre.append('if (desktop_api) input(&desktop, sizeof(desktop));')
        if cmd in ('vkCreateDescriptorPool', 'vkBeginCommandBuffer'):
            tag, ptr = ('inline_pool', 'pCreateInfo') if cmd == 'vkCreateDescriptorPool' else ('inheritance', 'pBeginInfo')
            if self.host:
                pre.append(f'if (interop_api) receive_{tag}({ptr});')
            else:
                pre.insert(0, f'const __typeof__(*{ptr}) *original = {ptr};')
                pre.append(f'if (interop_api) send_{tag}(original);')
        if cmd == 'vkCreateBuffer':
            if self.host:
                pre += ['VkBufferOpaqueCaptureAddressCreateInfo opaque = {.sType=VK_STRUCTURE_TYPE_BUFFER_OPAQUE_CAPTURE_ADDRESS_CREATE_INFO};',
                        'if (incoming.pos != incoming.len) { if (!copy_aware) fail(); input(&opaque.opaqueCaptureAddress,8); if (opaque.opaqueCaptureAddress) pCreateInfo->pNext = &opaque; }']
            else:
                pre.insert(0, 'const VkBufferOpaqueCaptureAddressCreateInfo *opaque = find_next(pCreateInfo->pNext, VK_STRUCTURE_TYPE_BUFFER_OPAQUE_CAPTURE_ADDRESS_CREATE_INFO);')
                pre.append('if (guest_api() == VK_API_VERSION_1_4 && opaque) input(&opaque->opaqueCaptureAddress,8); else if (external_api && external && external->handleTypes) input(&(uint64_t){0},8);')
        if cmd in ('vkCreateBuffer', 'vkGetDeviceBufferMemoryRequirements'):
            ptr = 'pCreateInfo' if cmd == 'vkCreateBuffer' else 'pInfo->pCreateInfo'
            if self.host:
                pre.append(f'receive_external_buffer(device, (VkBufferCreateInfo *){ptr});')
            else:
                pre.insert(0, f'const VkExternalMemoryBufferCreateInfo *external = find_next({ptr}->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO);')
                pre.append('if (external_api && external && external->handleTypes) send_object((uintptr_t)device,true);')
        if cmd == 'vkCreateFramebuffer':
            if self.host:
                pre.append('receive_framebuffer(pCreateInfo);')
            else:
                pre.insert(0, 'const VkFramebufferCreateInfo *original = pCreateInfo;')
                pre.append('send_framebuffer(original);')
        if cmd in ('vkCmdBeginRenderPass', 'vkCmdBeginRenderPass2'):
            if self.host:
                pre.append('receive_begin_views(pRenderPassBegin);')
            else:
                pre.insert(0, 'const void *views = pRenderPassBegin->pNext;')
                pre.append('send_begin_views(views);')
        if cmd == 'vkCreateRenderPass2':
            if self.host:
                pre.append('receive_resolves(pCreateInfo);')
            else:
                pre.insert(0, 'const VkRenderPassCreateInfo2 *original = pCreateInfo;')
                pre.append('if (resolve_api) send_resolves(original);')
        if cmd == 'vkCreateRenderPass':
            if self.host:
                pre += ['VkRenderPassMultiviewCreateInfo views = {0};', 'receive_multiview(pCreateInfo, &views);']
            else:
                pre.append('send_multiview(chain);')
        if cmd in ('vkGetDeviceImageMemoryRequirements', 'vkGetDeviceImageSparseMemoryRequirements',
                   'vkGetDeviceImageSubresourceLayout'):
            if self.host:
                pre += ['VkImageFormatListCreateInfo list = {0};',
                        'receive_formats(&((VkImageCreateInfo *)pInfo->pCreateInfo)->pNext, &list);']
            else:
                pre.insert(0, 'const void *chain = pInfo->pCreateInfo->pNext;')
                pre.append('send_formats(chain);')
        if cmd == 'vkCreateImage':
            if self.host:
                pre += ['VkImageFormatListCreateInfo list = {0};', 'receive_formats(&pCreateInfo->pNext, &list);']
            else:
                pre.append('send_formats(chain);')
        if cmd == 'vkCreateGraphicsPipelines':
            pre.append('receive_raster(pCreateInfos, createInfoCount);' if self.host else 'send_raster(original, createInfoCount);')

        if cmd == 'vkCreateImageView':
            pre.append('receive_view_usage(pCreateInfo);' if self.host else 'send_view_usage(chain);')
        if cmd == 'vkCreateSampler':
            pre.append('receive_border(pCreateInfo);' if self.host else 'send_border(chain);')
        if cmd in ('vkCreateSampler', 'vkCreateImageView'):
            if self.host:
                pre += ['VkSamplerYcbcrConversionInfo conv = {.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO};',
                        'if (incoming.pos != incoming.len) { input(&conv.conversion, 8); objects(&conv.conversion, 1, T_VkSamplerYcbcrConversion, false); conv.pNext = pCreateInfo->pNext; pCreateInfo->pNext = &conv; }']
            else:
                pre.append('send_conversion(chain);')
        if cmd == 'vkGetDescriptorSetLayoutSupport':
            if self.host:
                pre += ['pSupport->sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT;',
                        'VkDescriptorSetVariableDescriptorCountLayoutSupport variable = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_LAYOUT_SUPPORT};',
                        'if (active_api >= VK_API_VERSION_1_2 && incoming.pos != incoming.len && present(false)) pSupport->pNext = &variable;']
                extra = 'if (pSupport->pNext) output(&variable.maxVariableDescriptorCount, 4);'
            else:
                pre += ['VkDescriptorSetVariableDescriptorCountLayoutSupport *variable = NULL;',
                        'if (guest_api() >= VK_API_VERSION_1_2) variable = (void *)find_next(pSupport->pNext, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_LAYOUT_SUPPORT);',
                        'if (variable) present(true);']
                extra = 'if (variable) output(&variable->maxVariableDescriptorCount, 4);'
            out = ['output(&pSupport->supported, sizeof(pSupport->supported));', extra]
        if self.host:
            body = [f'case {op}: {{', *pre, 'check_end();']
            if cmd in ('vkCreateSemaphore','vkCreateFence'):
                prepare = 'prepare_export' if cmd == 'vkCreateSemaphore' else 'prepare_fence_export'
                precheck = ['uint32_t exportable=0;', 'VkResult export_result=VK_SUCCESS;',
                            'if (incoming.pos != incoming.len) {', '    input(&exportable,4);',
                            f'    export_result={prepare}(sem_device,pCreateInfo,exportable);', '}']
                body[-1:-1] = precheck
                out = ['output_semaphore(result ? VK_NULL_HANDLE : *pSemaphore,pCreateInfo,exportable,device);']
            if cmd == 'vkCreateFence':
                out = ['output_fence(result ? VK_NULL_HANDLE : *pFence,exportable,device);']
            if cmd == 'vkDestroyDevice':
                body.append('collect_exported_fences(device,true);')
            if cmd == 'vkDestroySemaphore':
                body.append('if (old_semaphore) release_counter(old_semaphore);')
            if cmd in ('vkWaitSemaphores', 'vkGetSemaphoreCounterValue'):
                body.append('pump_device(device);')
            if cmd in ('vkQueueSubmit', 'vkQueueSubmit2'):
                arm = 'arm_submits2' if cmd=='vkQueueSubmit2' else 'arm_submits'
                post.append(f'if (!result) {arm}(pSubmits,submitCount);')
            if cmd == 'vkSignalSemaphore':
                post.append('if (!result) pump_device(device);')
            if cmd == 'vkCreateInstance':
                body.append('VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion=active_api};')
                body.append('if (!pCreateInfo->pApplicationInfo) pCreateInfo->pApplicationInfo = &app;')
                post.append('if (result == VK_SUCCESS) active_instance = *pInstance;')
            if cmd == 'vkDestroyInstance':
                post = ['forget_instance(old_instance);']
            call = f'create_external_device({args}, ext.external, &native_external, ext.external_sem, &native_sync, ext.external_fence, &native_fence)' if cmd == 'vkCreateDevice' else f'DRIVER({cmd})({args})'
            if cmd in ('vkCreateSemaphore','vkCreateFence'):
                call = 'export_result ? export_result : ' + call
            if cmd == 'vkCreateInstance':
                # vkCreateInstance is a global command, including on a raw Turnip ICD.
                call = f'(turnip ? (PFN_vkCreateInstance)turnip(NULL, "vkCreateInstance") : vkCreateInstance)({args})'
            if cmd in modern:
                call = f'MODERN({cmd})({args})'
            if cmd not in ('vkCreateInstance', 'vkCreateDevice'):
                target = f'((PFN_{cmd})entry(owner_dispatch, {op}))'
                call = call.replace(f'DRIVER({cmd})', target).replace(f'MODERN({cmd})', target)
                if cmd in desktop_commands:
                    body.append('if (!desktop_api) fail();')
                elif cmd in modern:
                    body.append('if (active_api < VK_API_VERSION_1_2) fail();')
            if cmd == 'vkCreateInstance':
                out = ['uintptr_t id = store(result ? 0 : (uintptr_t)*pInstance, T_VkInstance);',
                       'if (id) init_dispatch(&table[id]);', 'output(&id, 8);']
            if cmd == 'vkCreateCommandPool':
                out = ['uintptr_t id = store(result ? 0 : (uintptr_t)*pCommandPool, T_VkCommandPool);',
                       'if (id) table[id].owner = owner_dispatch-table;', 'output(&id, 8);']
            if cmd == 'vkCreateDevice':
                body.append('(void)owner_dispatch;')
                body += ['struct sync_caps native_sync={0}, native_fence={0};', 'VkExternalMemoryHandleTypeFlagBits native_external = 0;', 'bool addresses = false, replay = false;',
                         'if (active_api == VK_API_VERSION_1_4) {',
                         '    const VkPhysicalDeviceVulkan12Features *a = pCreateInfo->pNext;',
                         '    if (!a || a->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) fail();',
                         '    addresses = a->bufferDeviceAddress; replay = a->bufferDeviceAddressCaptureReplay;',
                         '    if (addresses || replay) {',
                         '        VkPhysicalDeviceProperties props;',
                         '        DRIVER(vkGetPhysicalDeviceProperties)(physicalDevice, &props);',
                         '        if (!hardware_addresses(&props) || !addresses) fail();',
                         '    }',
                         '}']
                out = ['uintptr_t id = store(result ? 0 : (uintptr_t)*pDevice,T_VkDevice);',
                       'if (id) { init_dispatch(&table[id]); table[id].addresses = addresses; table[id].replay = replay; table[id].external = native_external; table[id].gpu = physicalDevice; table[id].external_sem = ext.external_sem; table[id].native_sem = native_sync.handles; table[id].joint_sem = native_sync.joint; table[id].native_fence = native_fence.handles; table[id].joint_fence = native_fence.joint; }', 'output(&id,8);']
            body.append((f'{ret} result = ' if result else '') + call + ';')
            if cmd == 'vkCreateImage':
                out = ['output_image(result ? VK_NULL_HANDLE : *pImage, pCreateInfo->format);']
            if cmd == 'vkGetPhysicalDeviceProperties':
                body.append('limit_properties(pProperties);')
            if result:
                body.append('output(&result, sizeof(result));')
            body.extend([*out,*post,'break; }'])
        else:
            error = '0' if address else 'VK_ERROR_DEVICE_LOST' if result else ''
            sliced = cmd in ('vkWaitForFences', 'vkWaitSemaphores')
            prefix = 'slice' if sliced else 'direct' if cmd in ('vkQueueWaitIdle','vkDeviceWaitIdle','vkDestroyDevice') else 'wrap'
            body = [f'static {ret} {prefix}_{cmd}({proto}) {{', f'BEGIN_CALL({error});']
            # Split before BEGIN_CALL acquires the transport lock. The single
            # region calls still use the normal command batching and wire ABI.
            if cmd == 'vkCmdCopyImageToBuffer':
                body[1:1] = ['if (regionCount && split_plane_readback(regionCount, pRegions[0].imageSubresource.aspectMask)) {',
                             '    for (uint32_t i=0; i<regionCount; ++i)',
                             '        wrap_vkCmdCopyImageToBuffer(commandBuffer, srcImage, srcImageLayout, dstBuffer, 1, pRegions+i);',
                             '    return;', '}']
            if cmd == 'vkCmdCopyImageToBuffer2':
                body[1:1] = ['const VkCopyImageToBufferInfo2 *info = pCopyImageToBufferInfo;',
                             'if (info->regionCount && split_plane_readback(info->regionCount, info->pRegions[0].imageSubresource.aspectMask)) {',
                             '    VkCopyImageToBufferInfo2 one = *info;',
                             '    one.regionCount = 1;',
                             '    for (uint32_t i=0; i<info->regionCount; ++i) {',
                             '        one.pRegions = info->pRegions+i;',
                             '        wrap_vkCmdCopyImageToBuffer2(commandBuffer, &one);',
                             '    }', '    return;', '}']
            if cmd == 'vkBeginCommandBuffer':
                # For primary buffers the application is free to supply an
                # undefined inheritance pointer. Never descend into it.
                body += ['VkCommandBufferBeginInfo begin = *pBeginInfo;',
                         'if (!secondary_command[(VK_LOADER_DATA *)commandBuffer-handles]) begin.pInheritanceInfo = NULL;',
                         'pBeginInfo = &begin;']
            if cmd == 'vkCreateDevice':
                body.insert(1, 'uint32_t family = wsi_family(physicalDevice, pCreateInfo);')
                body.insert(1, 'struct feature14 requested = empty_features14();')
                body.insert(2, 'if (guest_api() >= VK_API_VERSION_1_2) { requested = requested_features14(pCreateInfo->pNext); if (protected_requested(pCreateInfo->pNext) || (requested.v12.imagelessFramebuffer && !desktop_api) || !valid_features14(requested) || ((requested.v12.bufferDeviceAddress || requested.v12.bufferDeviceAddressCaptureReplay) && !addresses_supported(physicalDevice, &requested))) return VK_ERROR_FEATURE_NOT_PRESENT; }')
                body.insert(1, 'struct desktop_request desktop = desktop_request(pCreateInfo);')
                body.insert(1, 'VkDeviceCreateInfo ci = *pCreateInfo; uint32_t bits = device_features(&ci); pCreateInfo = &ci;')
                body[-1:-1] = ['if ((bits & (UML_NESTED_EXT | UML_INLINE_EXT | UML_UNUSED_EXT)) && !interop_api) return VK_ERROR_EXTENSION_NOT_PRESENT;',
                         'if ((bits & UML_UNUSED_FEATURE) && !(bits & UML_UNUSED_EXT)) return VK_ERROR_FEATURE_NOT_PRESENT;',
                         'if ((bits & UML_NESTED_FEATURES) && !(bits & UML_NESTED_EXT)) return VK_ERROR_FEATURE_NOT_PRESENT;',
                         'if (!interop_api && (requested.v13.inlineUniformBlock || requested.v13.descriptorBindingInlineUniformBlockUpdateAfterBind)) return VK_ERROR_FEATURE_NOT_PRESENT;',
                         'if (desktop.extensions & GL_MIRROR) requested.v12.samplerMirrorClampToEdge = VK_TRUE;',
                         'if (desktop.extensions & GL_INDIRECT) requested.v12.drawIndirectCount = VK_TRUE;',
                         'if (requested.v12.samplerMirrorClampToEdge && !maintenance2_api) return VK_ERROR_FEATURE_NOT_PRESENT;',
                         'desktop.extensions &= ~(GL_MIRROR | GL_INDIRECT); /* Promoted to core in 1.2. */',
                         'if (bits & UML_VIEWPORT_EXT) requested.v12.shaderOutputViewportIndex = requested.v12.shaderOutputLayer = VK_TRUE;',
                         'if (!interop_api && (requested.v12.shaderOutputViewportIndex || requested.v12.shaderOutputLayer || requested.v12.separateDepthStencilLayouts)) return VK_ERROR_FEATURE_NOT_PRESENT;',
                         'bits &= ~(UML_INLINE_EXT | UML_VIEWPORT_EXT); /* Promoted to core. */']
                body.insert(2, 'if ((bits & UML_REPLICATED_FEATURE) && !(bits & UML_REPLICATED_EXT)) return VK_ERROR_FEATURE_NOT_PRESENT;')
                body.insert(2, 'if ((bits & UML_REPLICATED_EXT) && !shader_api) return VK_ERROR_EXTENSION_NOT_PRESENT;')
                body.insert(2, 'if ((bits & UML_EXT_SEMAPHORE) && !timeline_api) return VK_ERROR_EXTENSION_NOT_PRESENT;')
                body.insert(2, 'if ((bits & UML_EXT_MEMORY) && !external_api) return VK_ERROR_EXTENSION_NOT_PRESENT;')
            if cmd == 'vkCreateFence':
                body[1:1] = ['const VkExportFenceCreateInfo *ex=find_next(pCreateInfo->pNext,VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO);',
                             'uint32_t exportable=ex ? ex->handleTypes : 0;',
                             'if (exportable && (!can_share_fence(device) || (exportable&~FENCE_HANDLES))) return VK_ERROR_INVALID_EXTERNAL_HANDLE;']
            if cmd == 'vkCreateSemaphore':
                body.insert(1, 'if (!external_semaphore_allowed(device,pCreateInfo)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;')
            if cmd == 'vkCreateBuffer':
                body.insert(1, 'if (!external_buffer_allowed(device,pCreateInfo)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;')
            if cmd == 'vkCreateImage':
                body.insert(1, 'if (shared_image_types(pCreateInfo)) return create_shared_image(device,pCreateInfo,pImage,NULL);')
            if cmd == 'vkGetImageMemoryRequirements':
                body.append('if (shared_requirements((uintptr_t)image,pMemoryRequirements,NULL)) { end_call(); return; }')
            if cmd == 'vkGetDeviceImageMemoryRequirements':
                body.insert(1, 'if (shared_image_types(pInfo->pCreateInfo)) { (void)create_shared_image(device,pInfo->pCreateInfo,NULL,pMemoryRequirements); return; }')
            if cmd == 'vkAllocateMemory':
                body.insert(1, 'if (pAllocateInfo->pNext) return allocate_chain(device, pAllocateInfo, pMemory);')
            if cmd in ('vkQueueSubmit','vkQueueSubmit2','vkQueueBindSparse'):
                body.append('sync_mappings(queues[(VK_LOADER_DATA *)queue - handles].device, true);')
            if cmd == 'vkFlushMappedMemoryRanges':
                body.append('sync_ranges(device, pMemoryRanges, memoryRangeCount, true);')
            if cmd == 'vkInvalidateMappedMemoryRanges':
                body.append('const VkMappedMemoryRange *original = pMemoryRanges;')
            if cmd == 'vkCreateDevice':
                body.insert(1, 'VkPhysicalDeviceMemoryProperties props = {0}; wrap_vkGetPhysicalDeviceMemoryProperties(physicalDevice, &props);')
                body.append('uint32_t available=probe_mapping(physicalDevice);')
                body.append('if ((bits & UML_EXT_FENCE) && (!interop_api || !(available & UML_EXT_FENCE))) { end_call(); return VK_ERROR_EXTENSION_NOT_PRESENT; }')
            if cmd == 'vkFreeMemory':
                body.append('drop_map(memory);')
            if cmd.startswith('vkDestroy') or cmd == 'vkFreeMemory':
                body.append(f'clear_private((uintptr_t){name(params[-2])});')
            if cmd == 'vkCreateInstance':
                body.append('uint32_t api = pCreateInfo->pApplicationInfo ? pCreateInfo->pApplicationInfo->apiVersion : 0;')
                body.append('if (guest_api() > VK_API_VERSION_1_1 && !negotiate_api()) { end_call(); return VK_ERROR_INCOMPATIBLE_DRIVER; }')
            send = 'call_host'
            if cmd.startswith('vkCmd') or cmd in ('vkUpdateDescriptorSets', 'vkFreeCommandBuffers',
                                                    'vkResetQueryPool', 'vkTrimCommandPool'):
                assert not result and not out
                send = 'record_command'
            body.extend([*pre, f'{send}({op});'])
            if result:
                body.append(f'{ret} result; output(&result,sizeof(result));')
            body.extend(out)
            if cmd == 'vkGetPhysicalDeviceMemoryProperties':
                body.append('prefer_coherent(pMemoryProperties);')
            if cmd == 'vkCreateDevice':
                body += ['if (!result) {', '    uint32_t mask = 0;',
                         '    for (uint32_t i=0; i<props.memoryTypeCount; ++i) if (!(props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) mask |= 1u << i;',
                         '    noncoherent[(VK_LOADER_DATA *)*pDevice-handles] = mask;', '}']
            if cmd == 'vkAllocateMemory':
                body.append('if (!result) track_allocation(device, *pMemory, pAllocateInfo->memoryTypeIndex, false);')
            for kind, readonly in [('Buffer', 'TRANSFER_SRC UNIFORM_TEXEL_BUFFER UNIFORM_BUFFER INDEX_BUFFER VERTEX_BUFFER INDIRECT_BUFFER'),
                                   ('Image', 'TRANSFER_SRC SAMPLED INPUT_ATTACHMENT')]:
                resource = kind.lower()
                if cmd == f'vkCreate{kind}':
                    mask = ' | '.join(f'VK_{kind.upper()}_USAGE_{flag}_BIT' for flag in readonly.split())
                    body.insert(1, f'bool source_only = !pCreateInfo->pNext && !pCreateInfo->flags && !(pCreateInfo->usage & ~({mask}));')
                    body.append(f'if (!result) access_map[(uintptr_t)*p{kind}].source_only = source_only;')
                    if kind == 'Buffer':
                        body.insert(1, 'bool readback = !pCreateInfo->pNext && !pCreateInfo->flags && pCreateInfo->usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT;')
                        body.append('if (!result) access_map[(uintptr_t)*pBuffer].readback = readback;')
                if cmd == f'vkBind{kind}Memory':
                    body.append(f'if (!result) track_binding((uintptr_t)memory, (uintptr_t){resource});')
                if cmd == f'vkBind{kind}Memory2':
                    body.insert(2, f'const VkBind{kind}MemoryInfo *bindings = pBindInfos;')
                    body.append(f'if (!result) for (uint32_t i=0; i<bindInfoCount; ++i) track_binding((uintptr_t)bindings[i].memory, (uintptr_t)bindings[i].{resource});')
            if cmd == 'vkAllocateCommandBuffers':
                body += ['if (!result) for (uint32_t i=0; i<pAllocateInfo->commandBufferCount; ++i)',
                         '    secondary_command[(VK_LOADER_DATA *)pCommandBuffers[i]-handles] = pAllocateInfo->level == VK_COMMAND_BUFFER_LEVEL_SECONDARY;']
            if cmd == 'vkCreateInstance':
                body.append('if (!result) app_api[(VK_LOADER_DATA *)*pInstance-handles] = api ? api : VK_API_VERSION_1_0;')
            if cmd == 'vkEnumeratePhysicalDevices':
                body.append('if (pPhysicalDevices && (result == VK_SUCCESS || result == VK_INCOMPLETE)) for (uint32_t i=0; i<*pPhysicalDeviceCount; ++i) app_api[(VK_LOADER_DATA *)pPhysicalDevices[i]-handles] = app_api[(VK_LOADER_DATA *)instance-handles];')
            if cmd == 'vkCreateDevice':
                body.append('if (!result) register_dispatch(*pDevice, physicalDevice, &ci, requested.v14.maintenance5);')
                body.append('if (result == VK_SUCCESS) { wsi_register(*pDevice, physicalDevice, family, requested.v12.timelineSemaphore); external_devices[(VK_LOADER_DATA *)*pDevice - handles] = bits & (UML_EXT_MEMORY|UML_EXT_SEMAPHORE|UML_EXT_FENCE); }')
            if cmd == 'vkCreateImage':
                body.append('if (!result) { image_formats[(uintptr_t)*pImage] = pCreateInfo->format; shared_reqs[(uintptr_t)*pImage].size=0; }')
            if cmd == 'vkGetDeviceQueue':
                body.append('if (*pQueue) register_queue(*pQueue, device, queueFamilyIndex, queueIndex);')
            if cmd == 'vkGetSemaphoreCounterValue':
                body.append('if (result == VK_SUCCESS) sync_counter(device, semaphore, *pValue);')
            if cmd in ('vkWaitForFences','vkWaitSemaphores','vkQueueWaitIdle','vkDeviceWaitIdle','vkGetFenceStatus'):
                owner = 'queues[(VK_LOADER_DATA *)queue - handles].device' if cmd == 'vkQueueWaitIdle' else 'device'
                body.append(f'if (result == VK_SUCCESS) sync_mappings({owner}, false);')
            if cmd == 'vkInvalidateMappedMemoryRanges':
                body.append('if (result == VK_SUCCESS) sync_ranges(device, original, memoryRangeCount, false);')
            body += ['end_call();', 'return result;' if result else '', '}']
            if sliced:
                # Release the connection lock between waits so other threads can signal.
                # Adreno 512 can fail a finite wait on a timeline with no submitted signal.
                # Poll via the same Vulkan call so WAIT_ANY and errors keep driver semantics.
                assert args.endswith(', timeout')
                limit = '0' if cmd == 'vkWaitSemaphores' else 'left < 4000000 ? left : 4000000'
                body.extend([f'static VkResult wrap_{cmd}({proto}) {{',
                             'uint64_t start = timeout == UINT64_MAX ? 0 : now_ns(), left = timeout;' + (' uint64_t delay = 200000;' if cmd == 'vkWaitSemaphores' else ''),
                             'for (;;) {',
                             f'    uint64_t part = {limit};',
                             f'    VkResult result = slice_{cmd}({args[:-7]}part);',
                             '    if (result != VK_TIMEOUT || left <= part) return result;',
                             '    uint64_t elapsed = timeout == UINT64_MAX ? 0 : now_ns() - start;',
                             '    if (elapsed >= timeout) return VK_TIMEOUT;',
                             '    left = timeout - elapsed;',
                             *(['    atomic_thread_fence(memory_order_seq_cst);',
                                '    if (!atomic_load_explicit(&lock_waiters, memory_order_seq_cst)) continue;',
                                '    uint64_t delay = 200000;'] if cmd == 'vkWaitForFences' else []),
                             '    nanosleep(&(struct timespec){.tv_nsec=left < delay ? left : delay}, NULL);',
                             *(['    if (delay < 2000000) delay = delay == 200000 ? 500000 : delay * 2;'] if cmd == 'vkWaitSemaphores' else []),
                             '    if (timeout == UINT64_MAX) continue;',
                             '    elapsed = now_ns() - start;',
                             '    if (elapsed >= timeout) return VK_TIMEOUT;',
                             '    left = timeout - elapsed;', '}', '}'])
        self.calls.append('\n    '.join(body))

    def generate(self):
        for op, cmd in enumerate(api, 1):
            if cmd not in custom:
                self.command(op, cmd)
        return '\n'.join(self.structs.values()), '\n'.join(self.calls)


out = Path(sys.argv[2])
for host in (True, False):
    structs, calls = Generator(host).generate()
    if host:
        # Each live instance/device owns its own table. A missing optional
        # entry fails only when invoked. Never mix Turnip and loader symbols.
        init = [f'static void init_dispatch(struct object *obj) {{',
                f'    obj->dispatch = calloc({len(api)+1}, sizeof(*obj->dispatch));',
                '    if (!obj->dispatch) fail();',
                '    PFN_vkGetInstanceProcAddr gi = turnip ? turnip : vkGetInstanceProcAddr;',
                '    PFN_vkGetDeviceProcAddr gd = NULL;',
                '    if (obj->type == T_VkDevice) {',
                '        gd = (PFN_vkGetDeviceProcAddr)gi(obj->instance, "vkGetDeviceProcAddr");',
                '        if (!gd) fail();', '    }']
        for op, cmd in enumerate(api, 1):
            if cmd in custom or cmd in ('vkCreateInstance', 'vkCreateDevice'):
                continue
            device = commands[cmd].findtext('param/type') in ('VkDevice','VkQueue','VkCommandBuffer')
            cond, proc = ('gd', 'gd((VkDevice)obj->handle') if device else ('!gd', 'gi(obj->instance')
            init.append(f'    if ({cond}) obj->dispatch[{op}] = {proc}, "{cmd}");')
        init.append('}')
        calls = '\n'.join(init) + '\nstatic void dispatch(uint32_t op) { switch (op) {\n' + calls + '\ndefault: fail(); }}'
    else:
        calls = promoted_features() + promoted_properties() + validate_features() + calls
        calls += '\n#include "idle.h"\n#include "queries.h"\n#include "wsi.h"\n#include "device11.h"\n'
        calls += '\nstatic PFN_vkVoidFunction lookup(const char *name) {\n'
        for cmd in api:
            if cmd not in modern:
                calls += f'    ENTRY({cmd});\n'
        calls += '    if (guest_api() >= VK_API_VERSION_1_2) {\n'
        for cmd in modern + local_modern:
            if cmd in desktop_commands:
                calls += f'        if (desktop_api) {{ ENTRY({cmd}); }}\n'
            else:
                calls += f'        ENTRY({cmd});\n'
        for alias in registry.findall('commands/command[@alias]'):
            if alias.get('alias') in modern + local_modern:
                calls += f'        if (!strcmp(name, "{alias.get("name")}")) return (PFN_vkVoidFunction)wrap_{alias.get("alias")};\n'
        calls += '        ENTRY(vkMapMemory2); ENTRY(vkUnmapMemory2);\n    }\n'
        calls += '    PFN_vkVoidFunction extra = lookup_device11(name); if (extra) return extra;\n'
        for cmd in ('CreateWaylandSurface', 'DestroySurface', 'GetPhysicalDeviceWaylandPresentationSupport',
                    'GetPhysicalDeviceSurfaceSupport', 'GetPhysicalDeviceSurfaceCapabilities',
                    'GetPhysicalDeviceSurfaceFormats', 'GetPhysicalDeviceSurfacePresentModes',
                    'CreateSwapchain', 'DestroySwapchain', 'GetSwapchainImages', 'AcquireNextImage', 'QueuePresent'):
            calls += f'    ENTRY(vk{cmd}KHR);\n'
        calls += '    return lookup_11(name);\n}\n'
    (out / ('server.inc' if host else 'client.inc')).write_text(structs + calls + "\n")
(out / 'scopes.inc').write_text(proc_scopes())
(out / 'objects.inc').write_text('enum { ' + ', '.join('T_' + t for t in handles) + ' };\n')

# Derive texel block geometry from the same registry as the driver headers.
rows = []
for f in registry.findall('formats/format'):
    if f.find('plane') is not None:
        continue
    extent = f.get('blockExtent', '1,1,1')
    size = f.get('blockSize')
    components = {c.get('name'): c.get('bits') for c in f.findall('component')}
    if 'D' in components or 'S' in components:
        depth = 2 if components.get('D') == '16' else 4 if 'D' in components else 0
        stencil = 1 if 'S' in components else 0
        size = f'(aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? {depth} : aspect == VK_IMAGE_ASPECT_STENCIL_BIT ? {stencil} : 0)'
    else:
        size = f'(aspect == VK_IMAGE_ASPECT_COLOR_BIT ? {size} : 0)'
    rows.append(f'case {f.get("name")}: return (struct texel_block){{{extent},{size}}};')
(out / 'formats.inc').write_text('\n'.join(rows) + '\n')
