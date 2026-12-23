//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Builds the admin screens twice from one route table: `vite build` makes the standalone page, and
// `vite build --mode plugin` the Tir Admin plugin beside it, one ES module with nothing left out,
// named by its content, and the manifest that names it. Both are served under BASE.

import { readFileSync } from "node:fs";
import react from "@vitejs/plugin-react";
import { defineConfig, type Plugin } from "vite";

const BASE = "/admin/";

// The release: CMakeLists.txt's number, which is the tag and `ilmarinend --version` too.
function release(): string {
	const found = /^project\(ilmarinen VERSION (\d+\.\d+\.\d+)/m.exec(readFileSync(new URL("../CMakeLists.txt", import.meta.url), "utf8"));
	if (!found?.[1]) throw new Error("no project version in CMakeLists.txt");
	return found[1];
}

function manifest(): Plugin {
	return {
		name: "tir-admin-manifest",
		generateBundle(_, bundle) {
			const entries = Object.values(bundle).filter(file => file.type === "chunk" && file.isEntry);
			if (entries.length !== 1 || !entries[0]) this.error(`one plugin module expected, ${entries.length} made`);
			this.emitFile({ type: "asset", fileName: "tir-admin.json", source: JSON.stringify({ contract: 1, version: release(), entry: BASE + entries[0].fileName }) });
		},
	};
}

// Under `npm run dev`, Vite forwards the REST API's paths to the running ilmarinend that
// ILMARINEN_URL names (its certificate is not checked here, in development only), so the page calls
// its own origin as it does in production.
const node = process.env["ILMARINEN_URL"];

export default defineConfig(({ mode }) => {
	if (mode !== "plugin") {
		return {
			base: BASE,
			plugins: [react()],
			build: { outDir: "build/page", emptyOutDir: true },
			server: { proxy: node ? { "/api": { target: node, secure: false } } : undefined },
		};
	}
	return {
		base: BASE,
		plugins: [react(), manifest()],
		// A library build leaves this for an importer to settle, and here there is none.
		define: { "process.env.NODE_ENV": JSON.stringify("production") },
		build: {
			outDir: "build/plugin",
			emptyOutDir: true,
			lib: { entry: "app/plugin.tsx", formats: ["es"] },
			rollupOptions: { output: { entryFileNames: "plugin-[hash].js" } },
		},
	};
});
