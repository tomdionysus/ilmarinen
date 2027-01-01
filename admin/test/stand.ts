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

// The cluster's settings as docs/api.md has them: each with its bounds, and https.idle_ms held at
// its default, a value inside its bounds refused naming the value in use. A refusal is in the
// service's words (directory/cluster_settings.cpp, refusal), which contract.test.ts checks.
export type Setting = { name: string; value: number | string | null; default: number | null; set: boolean; bounds: string };
type Rule = { least: number; most: number } | "url";
const RULES: Record<string, Rule> = {
	"lfs.max_object_bytes": { least: 1, most: 2 ** 36 },
	"ls_refs.max_prefixes": { least: 1, most: 2 ** 20 },
	"https.public_url": "url",
	"https.idle_ms": { least: 1000, most: 3600000 },
	"maintenance.index.max_unnamed_packs": { least: 0, most: 2 ** 20 },
	"maintenance.index.growth_divisor": { least: 0, most: 2 ** 20 },
};
export const settings = (): Setting[] => [
	{ name: "lfs.max_object_bytes", value: 2147483648, default: 2147483648, set: false, bounds: "a number of bytes, 1 to 68719476736 (64 GiB)" },
	{ name: "ls_refs.max_prefixes", value: 65536, default: 65536, set: false, bounds: "a number, 1 to 1048576" },
	{ name: "https.public_url", value: null, default: null, set: false, bounds: "https://<host>[:<port>], with no path" },
	{ name: "https.idle_ms", value: 120000, default: 120000, set: false, bounds: "milliseconds, 1000 to 3600000" },
	{ name: "maintenance.index.max_unnamed_packs", value: 16, default: 16, set: false, bounds: "a number, 0 to 1048576" },
	{ name: "maintenance.index.growth_divisor", value: 4, default: 4, set: false, bounds: "a number, 0 (the objects uncounted) to 1048576" },
];

// A PUT's refusal, or nothing when the value is taken.
function refusal(name: string, value: unknown): string | undefined {
	const rule = RULES[name];
	if (rule === "url") return typeof value === "string" && /^https:\/\/[^/]+$/.test(value) ? undefined : `${name} takes https://<host>[:<port>], with no path`;
	if (typeof value !== "number" || !Number.isInteger(value) || value < rule.least || value > rule.most) return `${name} takes ${settings().find(each => each.name === name)?.bounds}`;
	if (name === "https.idle_ms") return "https.idle_ms is held at 120000 until the git routes take a live idle: every node uses 120000";
	return undefined;
}

// How the service treats the next requests; a test sets it.
export type Service = {
	scopes: string[];
	// The WWW-Authenticate of a 401 to every request, when set.
	refusal: string | undefined;
	// The credentials the API was sent, in order.
	seen: string[];
	// The cluster's settings as the service holds them.
	settings: Setting[];
	// Each change the API was asked for, in order, with its body as sent.
	changes: { method: string; path: string; body: string }[];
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

async function body(request: IncomingMessage): Promise<string> {
	const chunks: Buffer[] = [];
	for await (const chunk of request) chunks.push(chunk as Buffer);
	return Buffer.concat(chunks).toString("utf8");
}

// The settings routes, as docs/api.md has them.
async function setting(service: Service, request: IncomingMessage, response: ServerResponse, path: string) {
	if (path === "/api/v1/settings" && request.method === "GET") return json(response, 200, { settings: service.settings });
	const held = service.settings.find(each => `/api/v1/settings/${each.name}` === path);
	if (held === undefined) return json(response, 404, { error: { code: "not_found", message: `no ${path}` } });
	if (request.method === "GET") return json(response, 200, held);
	const sent = await body(request);
	service.changes.push({ method: request.method ?? "", path, body: sent });
	if (request.method === "DELETE") {
		Object.assign(held, { value: held.default, set: false });
		return json(response, 200, held);
	}
	const { value } = JSON.parse(sent) as { value: unknown };
	const refused = refusal(held.name, value);
	if (refused !== undefined) return json(response, 422, { error: { code: "invalid", message: refused } });
	Object.assign(held, { value, set: true });
	json(response, 200, held);
}

export async function startStand() {
	const service: Service = { scopes: ["ilmarinen:read"], refusal: undefined, seen: [], settings: settings(), changes: [] };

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
		if (path.startsWith("/api/v1/settings")) return void setting(service, request, response, path);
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
