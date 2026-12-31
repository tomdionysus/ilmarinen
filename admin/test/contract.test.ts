//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The admin's own client against a real ilmarinend: every route the screens read answers, with at
// least the fields the stand-in (stand.ts) gives them, so the screens tested on the stand-in work on
// the node. The routes the screens read but the node does not serve yet wait on the Dannan 0.16.0
// pin; each is marked as failing, naming it, and its marker comes off when the pin lands. The first
// case passes now, so a failure of the start or the client is never taken for a missing route.

import { browserTimer } from "tir-admin-ui";
import { afterAll, beforeAll, expect, it } from "vitest";
import { IlmarinenApi } from "../app/api.ts";
import { type Node, startNode, trusting } from "./node.ts";
import { ANSWERS } from "./stand.ts";

const PIN = "waits on the Dannan 0.16.0 pin";

let node: Node | undefined;
let api: IlmarinenApi;

beforeAll(async () => {
	node = await startNode(process.env.ILMARINEND);
	const token = node.token;
	api = new IlmarinenApi(trusting(node.ca), browserTimer, node.base, async () => token);
}, 240_000);

afterAll(async () => {
	expect(await node?.stop()).toBe(0);
}, 60_000);

it("reads the signed-in account from the node", async () => {
	expect(await api.read("/api/v1/user")).toBeTypeOf("object");
});

it.fails(`names the caller and what it may do (${PIN})`, async () => {
	const caller = await api.whoami();
	expect(caller.subject).toBeTypeOf("string");
	expect(Array.isArray(caller.scopes)).toBe(true);
});

for (const [path, shape] of Object.entries(ANSWERS)) {
	it.fails(`answers ${path} with the fields the screens read (${PIN})`, async () => {
		const answer = await api.read<Record<string, unknown>>(path);
		expect(Object.keys(answer)).toEqual(expect.arrayContaining(Object.keys(shape)));
	});
}
