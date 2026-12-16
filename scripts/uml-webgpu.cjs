// Independent Dawn validation in the Debian guest. No browser flags or canvas.
'use strict';
const {create, globals} = require('./dawn.node');
Object.assign(globalThis, globals);
const gpu = create(['backend=vulkan']);
const expected = process.env.UML_VK_DRIVER;
const timeout = setTimeout(() => { console.error('WebGPU timed out'); process.exit(1); }, 60000);
const verify = require('./webgpu-verify.js');
async function run() {
    const adapter = await gpu.requestAdapter();
    if (!adapter || adapter.info.isFallbackAdapter !== false) throw Error('hardware Vulkan adapter required');
    const {vendor, device: model, description} = adapter.info;
    console.log(vendor, model, description);
    if (!/adreno/i.test(model) || !['vulkan','turnip'].includes(expected) || /turnip/i.test(model) !== (expected === 'turnip')) {
        throw Error('unexpected Vulkan driver');
    }
    const device = await adapter.requestDevice();
    try {
        const failure = new Promise((_, reject) => {
            device.lost.then(info => reject(Error(`device lost ${info.message}`)));
            device.addEventListener('uncapturederror', e => reject(e.error));
        });
        device.pushErrorScope('validation');
        const result = await Promise.race([verify(device), failure]);
        const error = await Promise.race([device.popErrorScope(), failure]);
        if (error) throw error;
        console.log(result);
    } finally { device.destroy(); }
}
run().then(() => clearTimeout(timeout)).catch(e => { console.error(e); process.exit(1); });
