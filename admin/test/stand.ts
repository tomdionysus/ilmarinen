//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Two origins on this machine: Ilmarinen's, which serves the built page, the built plugin and a
// stand-in for the API shaped as Tir Admin's admin-api.md has it, and a console's, whose page loads
// the plugin by its manifest and mounts it in a shadow root as the console does. The stand-in goes
// when ilmarinend serves these itself.

import { existsSync, readFileSync } from "node:fs";
import { createServer, type IncomingMessage, type Server, type ServerResponse } from "node:http";
import type { AddressInfo } from "node:net";
import { extname, join, normalize } from "node:path";
import { fileURLToPath } from "node:url";

const built = (path: string) => fileURLToPath(new URL(`../build/${path}`, import.meta.url));
const TYPES: Record<string, string> = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".css": "text/css", ".json": "application/json" };

export const TOKEN = "the-console-token";
export const BASE_PATH = "/c/local/ilmarinen";

const MEMBER = { failure_domain: "rack-a", capabilities: ["inbound"], incarnation: "a1", path_class: "public", vote: "voting", reachable: true, state: "present", absent_for_ms: null };
const PEER = { direct: true, inbound_capable: true, lanes: { control: "ordinary", data: "ordinary" }, rtt_ms: 18 };
export const ANSWERS: Record<string, Record<string, unknown>> = {
	"/api/v1/cluster": { id: "forge", items: [{ id: "node-1", address: "192.0.2.1:7447", state: "up", version: "0.1.2" }], next: null },
	"/api/v1/node": { id: "node-1", version: "0.1.2", uptime_s: 3600, checks: [{ name: "store", ok: true, detail: null }] },
	"/api/v1/dannan/members": { items: [{ ...MEMBER, id: "node-1" }, { ...MEMBER, id: "node-2" }], next: null },
	"/api/v1/dannan/peers": { path_class: "public", items: [{ ...PEER, id: "node-2" }], next: null },
	"/api/v1/dannan/partition": { reading: "whole", majority: true, members: 2, voting: 2, reachable: 2, unreachable: [], departed: [], draining: [], read_unix_ms: 1797148800000 },
	"/api/v1/dannan/clock": {
		issuing: true, out_of_bounds: false, why: null, wall_unix_ms: 1797148800000, offset_bound_ms: 2000, max_ahead_ms: 5000,
		offsets: [{ id: "node-2", offset_ms: -3 }], not_merged: 0, overflows: 0, raises_off_loop: 0,
	},
};

// How the service treats the next requests; a test sets it.
export type Service = {
	scopes: string[];
	// The WWW-Authenticate of a 401 to every request, when set.
	refusal: string | undefined;
	// The credentials the API was sent, in order.
	seen: string[];
};

const CONSOLE_PAGE = (service: string) => `<!doctype html><html lang="en"><head><title>Console</title><link rel="icon" href="data:,"></head><body><div id="place"></div>
<script type="module">
	const service = ${JSON.stringify(service)};
	const manifest = await (await fetch(service + "/.well-known/tir-admin.json")).json();
	const { default: plugin } = await import(service + manifest.entry);
	const root = document.getElementById("place").attachShadow({ mode: "open" });
	const asked = [];
	const undo = plugin.mount(root, {
		basePath: ${JSON.stringify(BASE_PATH)},
		apiBase: service,
		cluster: { id: "local", title: "Local" },
		account: { name: "Ada" },
		accessToken: async () => ${JSON.stringify(TOKEN)},
		reauthenticate: (acr, maxAge) => asked.push({ acr, maxAge }),
		log: { info() {}, error() {} },
	});
	window.stand = { manifest, contract: plugin.contract, root, asked, undo };
</script></body></html>`;

async function listen(handler: (request: IncomingMessage, response: ServerResponse, path: string) => void): Promise<{ origin: string; server: Server }> {
	const server = createServer((request, response) => handler(request, response, new URL(request.url ?? "/", "http://127.0.0.1").pathname));
	await new Promise<void>((resolve, reject) => server.once("error", reject).listen(0, "127.0.0.1", resolve));
	return { origin: `http://127.0.0.1:${(server.address() as AddressInfo).port}`, server };
}

function json(response: ServerResponse, status: number, body: unknown) {
	response.writeHead(status, { "Content-Type": "application/json", "Cache-Control": "no-store" }).end(JSON.stringify(body));
}

function file(response: ServerResponse, path: string) {
	if (!existsSync(path)) return void response.writeHead(404).end();
	response.writeHead(200, { "Content-Type": TYPES[extname(path)] ?? "application/octet-stream" }).end(readFileSync(path));
}

export async function startStand() {
	const service: Service = { scopes: ["ilmarinen:read"], refusal: undefined, seen: [] };

	const forge = await listen((request, response, path) => {
		response.setHeader("Access-Control-Allow-Origin", request.headers.origin === front.origin ? front.origin : "null");
		response.setHeader("Vary", "Origin");
		response.setHeader("Access-Control-Expose-Headers", "ETag, WWW-Authenticate");
		if (request.method === "OPTIONS") {
			return void response.writeHead(204, { "Access-Control-Allow-Headers": "Authorization, Content-Type, If-Match", "Access-Control-Allow-Methods": "GET, POST, PUT, PATCH, DELETE" }).end();
		}
		if (path === "/.well-known/tir-admin.json") return file(response, built("plugin/tir-admin.json"));
		if (path.startsWith("/admin/plugin-")) return file(response, built(`plugin/${path.slice("/admin/".length)}`));
		if (path.startsWith("/admin/")) {
			const asset = built(join("page", normalize(path.slice("/admin/".length))));
			if (extname(path) !== "") return file(response, asset);
			response.setHeader("Set-Cookie", "session=page; HttpOnly; SameSite=Strict; Path=/");
			return file(response, built("page/index.html"));
		}
		const page = request.headers.cookie?.includes("session=page") === true;
		service.seen.push(request.headers.authorization ?? (page ? "session" : "none"));
		if (service.refusal !== undefined || (!page && request.headers.authorization !== `Bearer ${TOKEN}`)) {
			response.setHeader("WWW-Authenticate", service.refusal ?? 'Bearer realm="ilmarinen"');
			return json(response, 401, { error: { code: service.refusal?.includes("insufficient") ? "step_up_required" : "unauthorized", message: "Sign on again" } });
		}
		if (path === "/api/v1/whoami") return json(response, 200, { subject: "person-1", name: "Ada", scopes: service.scopes });
		if (path in ANSWERS) return json(response, 200, ANSWERS[path]);
		json(response, 404, { error: { code: "not_found", message: `no ${path}` } });
	});
	const front: Awaited<ReturnType<typeof listen>> = await listen((_, response) => void response.writeHead(200, { "Content-Type": "text/html; charset=utf-8" }).end(CONSOLE_PAGE(forge.origin)));

	return {
		forge: forge.origin,
		console: front.origin,
		service,
		async stop() {
			for (const { server } of [front, forge]) {
				server.closeAllConnections();
				await new Promise(resolve => server.close(resolve));
			}
		},
	};
}
