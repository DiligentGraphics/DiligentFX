// Checked byte operations never expose a view into native memory.

const ByteArray = Uint8Array;
const arrayPrototype = Object.getPrototypeOf(ByteArray.prototype);
const getBuffer = Object.getOwnPropertyDescriptor(arrayPrototype, "buffer").get;
const getOffset = Object.getOwnPropertyDescriptor(arrayPrototype, "byteOffset").get;
const getLength = Object.getOwnPropertyDescriptor(arrayPrototype, "byteLength").get;
const getTypeName = Object.getOwnPropertyDescriptor(arrayPrototype, Symbol.toStringTag).get;
const setBytes = ByteArray.prototype.set;

export function isTypedArray(value, Type) {
    // Read the internal typed-array brand, independent of the caller's realm or
    // an overridden Symbol.toStringTag. instanceof rejects foreign-realm views.
    return getTypeName.call(value) === Type.name;
}

export function typedArray(value, Type) {
    if (!isTypedArray(value, Type)) throw new TypeError(`Expected ${Type.name}`);
    // Normalize caller views without invoking overridden getters, methods, or
    // species constructors. Constructing the view also rejects detached buffers.
    return new Type(getBuffer.call(value), getOffset.call(value), getLength.call(value) / Type.BYTES_PER_ELEMENT);
}

export function byteArray(value) {
    return typedArray(value, ByteArray);
}

function range(offset, count, length) {
    if (!Number.isSafeInteger(offset) || offset < 0 || offset > length || count > length - offset) {
        throw new RangeError("Byte range is outside the access scope");
    }
}

export function byteLength(value) {
    if (typeof value === "bigint") {
        if (value < 0n || value > 0xffffffffn) throw new RangeError("Byte length exceeds Wasm32 memory");
        return Number(value);
    }
    if (!Number.isSafeInteger(value) || value < 0 || value > 0xffffffff) {
        throw new RangeError("Byte length exceeds Wasm32 memory");
    }
    return value;
}

export function createByteAccess(view, getHeap, address, length, writable, release, rowBytes = length, stride = rowBytes) {
    let releaseStatus;

    function heap(offset, count) {
        if (view === null) {
            throw new Error("Byte access has been disposed");
        }
        range(offset, count, length);
        // Shared memory growth preserves the validated range. Unshared growth
        // can detach the cached heap view, in which case its byte length is zero.
        if (view.byteLength === 0) {
            view = getHeap();
        }
        return view;
    }

    // Logical offsets skip padding and follow the source's signed row stride.
    function position(offset) {
        return address + offset + Math.floor(offset / rowBytes) * (stride - rowBytes);
    }

    function copy(target, offset) {
        const source = heap(offset, target.byteLength);
        const buffer = getBuffer.call(source);
        for (let written = 0; written < target.byteLength;) {
            const remaining = target.byteLength - written;
            const count = stride === rowBytes ? remaining : Math.min(remaining, rowBytes - offset % rowBytes);
            setBytes.call(target, new ByteArray(buffer, position(offset), count), written);
            written += count;
            offset += count;
        }
    }

    const access = {
        get disposed() { return view === null; },
        get byteLength() { heap(0, 0); return length; },
        readByte(index) { return heap(index, 1)[position(index)]; },
        copyTo(destination, sourceOffset = 0) {
            copy(byteArray(destination), sourceOffset);
        },
        toUint8Array() {
            heap(0, 0);
            const bytes = new ByteArray(length);
            copy(bytes, 0);
            return bytes;
        },
        dispose() {
            if (view !== null) {
                // Release consumes the scope even if the native API reports an
                // error. Mark it closed first, including during reentrant calls.
                view = null;
                releaseStatus = release();
            }
            return releaseStatus;
        },
    };
    if (writable) {
        access.writeByte = (index, value) => {
            if (!Number.isInteger(value) || value < 0 || value > 255) throw new RangeError("Expected a byte value");
            heap(index, 1)[address + index] = value;
        };
        access.copyFrom = (source, destinationOffset = 0) => {
            const bytes = byteArray(source);
            setBytes.call(heap(destinationOffset, bytes.byteLength), bytes, address + destinationOffset);
        };
    }
    return Object.freeze(access);
}
