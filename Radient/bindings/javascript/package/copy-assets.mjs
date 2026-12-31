#!/usr/bin/env node
import {existsSync} from "node:fs";
import {cp, mkdir, rm} from "node:fs/promises";
import {resolve} from "node:path";

const destination = process.argv[2];
if (!destination || process.argv.length !== 3) {
    console.error("Usage: radient-copy-assets <destination-directory>");
    process.exitCode = 1;
} else {
    const source = new URL("./dist/", import.meta.url);
    await mkdir(resolve(destination), {recursive: true});
    await cp(source, resolve(destination), {recursive: true});
    // A local build without a cache must not pick up a previous SDK's archive.
    const cache = "RadientRenderStateCache.bin";
    if (!existsSync(new URL(cache, source))) {
        await rm(resolve(destination, cache), {force: true});
    }
}
