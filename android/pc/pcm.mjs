// SPDX-License-Identifier: MPL-2.0
// TCP chunks need not end on sample or stereo frame boundaries.
export function pcmBlocks(emit) {
    const block = new Uint8Array(3840);
    const samples = new DataView(block.buffer);
    let used = 0;
    return (bytes) => {
        for (let i = 0; i < bytes.length; ) {
            const n = Math.min(bytes.length - i, block.length - used);
            block.set(bytes.subarray(i, i + n), used);
            used += n;
            i += n;
            if (used !== block.length) continue;
            const left = new Float32Array(960),
                right = new Float32Array(960);
            for (let j = 0; j < 960; j++) {
                left[j] = samples.getInt16(j * 4, true) / 32768;
                right[j] = samples.getInt16(j * 4 + 2, true) / 32768;
            }
            emit(left, right);
            used = 0;
        }
    };
}
