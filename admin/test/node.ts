//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// One real ilmarinend, made as an operator makes a first node (docs/install.md): a cluster key, an
// ECDSA certificate, custody under a passphrase, `init` for the first administrator's token, then
// serve. Both listeners take port 0 and the node says the HTTPS one it bound, so the start waits on
// that line rather than asking a port. Its files are under the admin's build/, removed on stop.

import { type ChildProcess, execFile, spawn } from "node:child_process";
import { randomBytes } from "node:crypto";
import { mkdir, readFile, rm, writeFile } from "node:fs/promises";
import { request } from "node:https";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";

const run = promisify(execFile);

export type Node = { base: string; token: string; ca: string; stop: () => Promise<number | null> };

// What every invocation of the node is given: its files, and 127.0.0.1 with any port.
const flags = (dir: string) => [
	"--cluster-state", `${dir}/state`, "--cluster-key", `${dir}/cluster.key`, "--cluster-custody-passphrase-env", "ILM_TEST_PASSPHRASE",
	"--cluster-listen-address", "127.0.0.1", "--cluster-listen-port", "0",
	"--https-listen-address", "127.0.0.1", "--https-listen-port", "0", "--https-tls-certificate", `${dir}/cert.pem`, "--https-tls-key", `${dir}/key.pem`,
	"--storage-data-path", `${dir}/data`, "--storage-data-limit", "1073741824", "--storage-data-reserve-free", "0",
];

// Resolves with the port once the node says it serves, or rejects when it ends first or `deadline` passes.
const serving = (child: ChildProcess, deadline: number) => new Promise<number>((resolve, reject) => {
	let said = "";
	const timer = setTimeout(() => reject(new Error(`ilmarinend did not serve within ${deadline} ms:\n${said}`)), deadline);
	const read = (chunk: Buffer) => {
		said += chunk.toString();
		const port = /serving smart HTTP on port (\d+)/.exec(said);
		if (port) {
			clearTimeout(timer);
			resolve(Number(port[1]));
		}
	};
	child.stdout?.on("data", read);
	child.stderr?.on("data", read);
	child.once("exit", code => {
		clearTimeout(timer);
		reject(new Error(`ilmarinend ended (${code}) before it served:\n${said}`));
	});
});

export async function startNode(binary: string | undefined): Promise<Node> {
	if (!binary) throw new Error("ILMARINEND names no binary: the admin step (tools/ci.sh admin) builds ilmarinend and sets it");
	const dir = fileURLToPath(new URL(`../build/node-${process.pid}`, import.meta.url));
	await rm(dir, { recursive: true, force: true });
	await mkdir(`${dir}/state`, { recursive: true });
	await mkdir(`${dir}/data`);
	await writeFile(`${dir}/cluster.key`, `${randomBytes(32).toString("hex")}\n`, { mode: 0o600 });
	await run("openssl", [
		"req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-days", "1", "-subj", "/CN=localhost",
		"-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1", "-keyout", `${dir}/key.pem`, "-out", `${dir}/cert.pem`,
	]);
	const env = { ...process.env, ILM_TEST_PASSPHRASE: randomBytes(16).toString("hex") };
	await run(binary, [...flags(dir), "--init-custody"], { env, timeout: 60_000 });
	const { stdout } = await run(binary, [...flags(dir), "--init-shards", "4", "init"], { env, timeout: 120_000 });
	const token = stdout.trim();
	const child = spawn(binary, flags(dir), { env, stdio: ["ignore", "pipe", "pipe"] });
	const ended = new Promise<number | null>(resolve => child.once("exit", code => resolve(code)));
	const port = await serving(child, 60_000).catch(async error => {
		child.kill("SIGKILL");
		await ended;
		throw error;
	});
	return {
		base: `https://127.0.0.1:${port}`,
		token,
		ca: await readFile(`${dir}/cert.pem`, "utf8"),
		stop: async () => {
			child.kill("SIGTERM");
			const code = await ended;
			await rm(dir, { recursive: true, force: true });
			return code;
		},
	};
}

// The client's fetch, over node:https trusting only the node's own certificate.
export const trusting = (ca: string): typeof fetch => async (input, init) => {
	const asked = new Request(input, init);
	const body = asked.body ? Buffer.from(await asked.arrayBuffer()) : undefined;
	return new Promise<Response>((resolve, reject) => {
		const outgoing = request(asked.url, { method: asked.method, headers: Object.fromEntries(asked.headers), ca, signal: asked.signal }, incoming => {
			const chunks: Buffer[] = [];
			incoming.on("data", (chunk: Buffer) => chunks.push(chunk));
			incoming.on("error", reject);
			incoming.on("end", () => {
				const headers = new Headers();
				for (const [name, value] of Object.entries(incoming.headers)) {
					for (const one of Array.isArray(value) ? value : value === undefined ? [] : [value]) headers.append(name, one);
				}
				const status = incoming.statusCode ?? 0;
				resolve(new Response(status === 204 || status === 304 ? null : Buffer.concat(chunks), { status, headers }));
			});
		});
		outgoing.on("error", reject);
		outgoing.end(body);
	});
};
