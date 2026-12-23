//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The built admin screens in a real browser, as Tir Admin's plugins.md has a service give them: the
// plugin mounted by a console on another origin, and the same screens on Ilmarinen's own page.

import { readFileSync } from "node:fs";
import { type Browser, type BrowserContext, chromium, type Page } from "playwright";
import { afterAll, afterEach, beforeAll, beforeEach, describe, expect, it } from "vitest";
import { BASE_PATH, startStand, TOKEN } from "./stand.ts";

type Stand = { manifest: { contract: number; version: string; entry: string }; contract: number; root: ShadowRoot; asked: { acr?: string; maxAge?: number }[]; undo: () => void };
declare global {
	interface Window {
		stand: Stand;
		// What listens for the address changing, where a test counts it.
		following: Set<unknown>;
	}
}

let stand: Awaited<ReturnType<typeof startStand>>;
let browser: Browser;
let context: BrowserContext;
let page: Page;
let faults: string[];

beforeAll(async () => {
	stand = await startStand();
	browser = await chromium.launch();
}, 60_000);

afterAll(async () => {
	await browser?.close();
	await stand?.stop();
});

beforeEach(async () => {
	Object.assign(stand.service, { scopes: ["ilmarinen:read"], refusal: undefined, seen: [] });
	context = await browser.newContext();
	page = await context.newPage();
	page.setDefaultTimeout(5_000);
	faults = [];
	page.on("pageerror", error => faults.push(String(error)));
});

afterEach(async () => {
	await context.close();
	expect(faults).toEqual([]);
});

const inConsole = async (path = "") => {
	await page.goto(`${stand.console}${BASE_PATH}${path}`);
	await page.waitForFunction(() => window.stand !== undefined);
};
const region = (name: string) => page.getByRole("region", { name, exact: true });

describe("the plugin in a console", () => {
	it("is named by its manifest, with this release and a file name of its content", async () => {
		await inConsole();
		const { manifest, contract } = await page.evaluate(() => ({ manifest: window.stand.manifest, contract: window.stand.contract }));
		const release = /^project\(ilmarinen VERSION (\d+\.\d+\.\d+)/m.exec(readFileSync(new URL("../../CMakeLists.txt", import.meta.url), "utf8"))?.[1];
		expect(contract).toBe(1);
		expect(manifest).toEqual({ contract: 1, version: release, entry: expect.stringMatching(/^\/admin\/plugin-[\w-]{8,}\.js$/) });
	});

	it("draws the overview, asking the service with the console's token alone", async () => {
		await inConsole();
		await region("You").getByText("Ada", { exact: true }).waitFor();
		await region("This node").getByText("0.1.2", { exact: true }).waitFor();
		await region("The cluster").getByRole("row", { name: /node-1/ }).waitFor();
		expect(new Set(stand.service.seen)).toEqual(new Set([`Bearer ${TOKEN}`]));
	});

	it("draws only in its shadow root, with its own styles, and leaves the account to the console", async () => {
		await inConsole();
		await region("You").waitFor();
		const drawn = await page.evaluate(() => ({
			sheets: window.stand.root.adoptedStyleSheets.length,
			display: getComputedStyle(window.stand.root.querySelector(".admin.embedded")!).display,
			outside: document.head.querySelectorAll("style, link[rel=stylesheet]").length + document.adoptedStyleSheets.length,
			body: [...document.body.children].map(each => each.id || each.tagName),
			account: window.stand.root.querySelector(".account, .brand"),
		}));
		expect(drawn).toEqual({ sheets: 1, display: "flex", outside: 0, body: ["place", "SCRIPT"], account: null });
	});

	it("keeps every address under the console's base path", async () => {
		await inConsole("/dannan/peers");
		await page.getByRole("row", { name: /node-2/ }).getByText("18 ms").waitFor();
		await page.getByRole("link", { name: "Members", exact: true }).click();
		await page.getByRole("row", { name: /node-1/ }).waitFor();
		expect(new URL(page.url()).pathname).toBe(`${BASE_PATH}/dannan/members`);
	});

	it("shows no section whose scope the caller lacks", async () => {
		stand.service.scopes = [];
		await inConsole();
		await region("You").getByText("Ada", { exact: true }).waitFor();
		await page.getByRole("link", { name: "Overview", exact: true }).waitFor();
		expect(await page.getByRole("link", { name: "Members", exact: true }).count()).toBe(0);
	});

	it("asks the console to sign on again on a 401, at the level and age the service names", async () => {
		stand.service.refusal = 'Bearer error="insufficient_user_authentication", acr_values="urn:lugh:acr:phr", max_age="300"';
		await inConsole();
		await page.waitForFunction(() => window.stand.asked.length > 0);
		expect(await page.evaluate(() => window.stand.asked[0])).toEqual({ acr: "urn:lugh:acr:phr", maxAge: 300 });
	});

	it("leaves nothing drawn, and no longer follows the address, once taken away", async () => {
		await page.addInitScript(() => {
			window.following = new Set();
			const { addEventListener, removeEventListener } = window;
			window.addEventListener = (...given: Parameters<typeof addEventListener>) => {
				if (given[0] === "popstate") window.following.add(given[1]);
				addEventListener.apply(window, given);
			};
			window.removeEventListener = (...given: Parameters<typeof removeEventListener>) => {
				if (given[0] === "popstate") window.following.delete(given[1]);
				removeEventListener.apply(window, given);
			};
		});
		await inConsole();
		await region("You").getByText("Ada", { exact: true }).waitFor();
		const state = () => page.evaluate(() => ({ following: window.following.size, drawn: window.stand.root.childElementCount }));
		expect(await state()).toEqual({ following: 1, drawn: 1 });
		await page.evaluate(() => window.stand.undo());
		expect(await state()).toEqual({ following: 0, drawn: 0 });
	});
});

describe("the standalone page", () => {
	it("shows the same screens under /admin/, with who is signed on, by the page's own session", async () => {
		await page.goto(`${stand.forge}/admin/`);
		await region("You").getByText("Ada", { exact: true }).waitFor();
		await page.getByRole("heading", { name: "Ilmarinen", exact: true }).waitFor();
		await page.getByRole("link", { name: "Peers", exact: true }).click();
		await page.getByRole("row", { name: /node-2/ }).waitFor();
		expect(new URL(page.url()).pathname).toBe("/admin/dannan/peers");
		expect(new Set(stand.service.seen)).toEqual(new Set(["session"]));
	});

	it("says so where there is no such page", async () => {
		await page.goto(`${stand.forge}/admin/nothing/here`);
		await page.getByRole("heading", { name: "Not here" }).waitFor();
	});
});
