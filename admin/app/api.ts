//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Ilmarinen's REST API as the screens ask it, over the library's client.

import { ApiClient } from "tir-admin-ui";

export type Caller = { subject: string; name: string | null; scopes: string[] };

// One of the cluster's settings, as the service lists it: `value` is what the cluster uses, the
// default while it is not set; https.public_url has no default (null).
export type Setting = { name: string; value: number | string | null; default: number | null; set: boolean; bounds: string };

export class IlmarinenApi extends ApiClient {
	// The caller, and what they may do here, as the service itself says.
	whoami = async () => (await this.send<Caller>("GET", "/api/v1/whoami")).value;

	settings = async () => (await this.send<{ settings: Setting[] }>("GET", "/api/v1/settings")).value.settings;
	setSetting = (name: string, value: number | string) => this.change<Setting>("PUT", `/api/v1/settings/${name}`, { value });
	clearSetting = (name: string) => this.change<Setting>("DELETE", `/api/v1/settings/${name}`);
}
