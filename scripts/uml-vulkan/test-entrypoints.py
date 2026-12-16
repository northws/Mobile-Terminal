#!/usr/bin/env python3
"""Check ICD exports against Vulkan core commands in the pinned vk.xml.

The lookup is local to our ICD and does not create an instance. A non-null
address only verifies routing, not driver support or Vulkan conformance.
"""
import ctypes
import os
import sys
import xml.etree.ElementTree as ET


# Remove a name here when adding and testing its implementation. Changes to
# the registry must not silently lower the set of available entry points.
missing = {
    '1.2': {'vkGetBufferDeviceAddress', 'vkGetBufferOpaqueCaptureAddress',
            'vkGetDeviceMemoryOpaqueCaptureAddress'},
    '1.3': {'vkCreatePrivateDataSlot', 'vkDestroyPrivateDataSlot', 'vkSetPrivateData',
            'vkGetPrivateData', 'vkGetPhysicalDeviceToolProperties',
            'vkGetDeviceBufferMemoryRequirements', 'vkGetDeviceImageMemoryRequirements',
            'vkGetDeviceImageSparseMemoryRequirements'},
    '1.4': {'vkCopyImageToImage', 'vkCopyImageToMemory', 'vkCopyMemoryToImage',
            'vkGetDeviceImageSubresourceLayout', 'vkGetImageSubresourceLayout2',
            'vkTransitionImageLayout', 'vkCmdPushDescriptorSetWithTemplate',
            'vkCmdPushDescriptorSetWithTemplate2'},
}


def vulkan(node):
    return 'vulkan' in node.get('api', 'vulkan').split(',')


def main(xml, library):
    core = {}
    for feature in ET.parse(xml).findall('feature'):
        if not vulkan(feature):
            continue
        version = feature.attrib['number']
        commands = core.setdefault(version, set())
        for req in feature.findall('require'):
            if vulkan(req):
                commands.update(c.attrib['name'] for c in req.findall('command') if vulkan(c))
    if set(core) != {'1.0', '1.1', '1.2', '1.3', '1.4'} or not all(core.values()):
        raise RuntimeError(f'Unexpected Vulkan feature sections: {sorted(core)}')
    lookup = ctypes.CDLL(library).vk_icdGetInstanceProcAddr
    lookup.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lookup.restype = ctypes.c_void_p
    for profile in ('1.1', '1.4'):
        os.environ['UML_VK_API'] = profile
        for version, commands in sorted(core.items()):
            absent = {name for name in commands if not lookup(None, name.encode('ascii'))}
            expected = commands if version > profile else missing.get(version, set())
            if absent != expected:
                raise RuntimeError(f'{profile} core {version} lost {sorted(absent - expected)}, '
                                   f'unexpected {sorted(expected - absent)}')
            if version <= profile:
                print(f'UML ICD {profile} core {version} routes {len(commands)-len(absent)}/{len(commands)}')


if __name__ == '__main__':
    main(*sys.argv[1:])
