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
import { BASE_PATH, settings, startStand, TOKEN } from "./stand.ts";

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
	Object.assign(stand.service, { scopes: ["ilmarinen:read"], refusal: undefined, seen: [], settings: settings(), changes: [] });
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

// The cluster's settings (TODO/2027-01-01-cluster-settings.md, "The API"; docs/api.md): the six,
// each with its value, its default, whether it is set and its bounds; set by PUT with the value in
// its own type, returned to the default by DELETE; a refusal is the service's, shown as it gave it,
// and what is shown is what the service answered. An administrator's alone (ilmarinen:admin).
describe("the cluster's settings", () => {
	const row = (name: string) => page.getByRole("row", { name: new RegExp(`^${name.replaceAll(".", "\\.")}\\b`) });
	const open = async (name: string) => {
		stand.service.scopes = ["ilmarinen:admin"];
		await inConsole("/settings");
		await row(name).click();
	};

	it("lists the six, each with its value, its default, whether it is set and its bounds", async () => {
		stand.service.scopes = ["ilmarinen:admin"];
		await inConsole();
		await page.getByRole("link", { name: "Settings", exact: true }).click();
		expect(new URL(page.url()).pathname).toBe(`${BASE_PATH}/settings`);
		await row("lfs.max_object_bytes").waitFor();
		expect(await page.getByRole("table", { name: "Settings" }).locator("tbody tr").count()).toBe(6);
		expect(await row("lfs.max_object_bytes").locator("td").allTextContents()).toEqual(["lfs.max_object_bytes", "2147483648", "2147483648", "no", "a number of bytes, 1 to 68719476736 (64 GiB)"]);
		expect(await row("https.public_url").locator("td").allTextContents()).toEqual(["https.public_url", "not set", "none", "no", "https://<host>[:<port>], with no path"]);
	});

	it("is not offered to a caller without ilmarinen:admin", async () => {
		stand.service.scopes = ["ilmarinen:read"];
		await inConsole();
		await region("You").getByText("Ada", { exact: true }).waitFor();
		expect(await page.getByRole("link", { name: "Settings", exact: true }).count()).toBe(0);
	});

	it("sets a number as a JSON number, and shows the setting as the service answered", async () => {
		await open("lfs.max_object_bytes");
		await page.getByRole("textbox", { name: "Value", exact: true }).fill("1048576");
		await page.getByRole("button", { name: "Save", exact: true }).click();
		await row("lfs.max_object_bytes").getByRole("cell", { name: "yes", exact: true }).waitFor();
		expect(stand.service.changes).toEqual([{ method: "PUT", path: "/api/v1/settings/lfs.max_object_bytes", body: '{"value":1048576}' }]);
		expect(await row("lfs.max_object_bytes").locator("td").nth(1).textContent()).toBe("1048576");
	});

	it("sets https.public_url as a JSON string", async () => {
		await open("https.public_url");
		await page.getByRole("textbox", { name: "Value", exact: true }).fill("https://git.example.com");
		await page.getByRole("button", { name: "Save", exact: true }).click();
		await row("https.public_url").getByRole("cell", { name: "https://git.example.com", exact: true }).waitFor();
		expect(stand.service.changes).toEqual([{ method: "PUT", path: "/api/v1/settings/https.public_url", body: '{"value":"https://git.example.com"}' }]);
	});

	it("shows the service's refusal as it gave it, and the setting as it was", async () => {
		await open("https.idle_ms");
		await page.getByRole("textbox", { name: "Value", exact: true }).fill("5000");
		await page.getByRole("button", { name: "Save", exact: true }).click();
		await page.getByText("https.idle_ms is held at 120000 until the git routes take a live idle: every node uses 120000").waitFor();
		expect(await row("https.idle_ms").locator("td").allTextContents()).toEqual(["https.idle_ms", "120000", "120000", "no", "milliseconds, 1000 to 3600000"]);
	});

	it("leaves to the service a number no JavaScript number holds exactly, sending its digits as they were typed", async () => {
		await open("lfs.max_object_bytes");
		await page.getByRole("textbox", { name: "Value", exact: true }).fill("18446744073709551616");
		await page.getByRole("button", { name: "Save", exact: true }).click();
		await page.getByText("lfs.max_object_bytes takes a number of bytes, 1 to 68719476736 (64 GiB)", { exact: true }).waitFor();
		expect(stand.service.changes).toEqual([{ method: "PUT", path: "/api/v1/settings/lfs.max_object_bytes", body: '{"value":"18446744073709551616"}' }]);
	});

	it("returns a setting to its default once asked, by DELETE", async () => {
		Object.assign(stand.service.settings[1], { value: 100, set: true });
		await open("ls_refs.max_prefixes");
		await page.getByRole("button", { name: "Return to default", exact: true }).click();
		expect(stand.service.changes).toEqual([]);
		await page.getByRole("dialog").getByRole("button", { name: "Return", exact: true }).click();
		await row("ls_refs.max_prefixes").getByRole("cell", { name: "no", exact: true }).waitFor();
		expect(stand.service.changes).toEqual([{ method: "DELETE", path: "/api/v1/settings/ls_refs.max_prefixes", body: "" }]);
		expect(await row("ls_refs.max_prefixes").locator("td").nth(1).textContent()).toBe("65536");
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
