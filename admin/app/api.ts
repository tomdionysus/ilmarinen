//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Ilmarinen's REST API as the screens ask it, over the library's client.

import { ApiClient } from "tir-admin-ui";

export type Caller = { subject: string; name: string | null; scopes: string[] };

export class IlmarinenApi extends ApiClient {
	// The caller, and what they may do here, as the service itself says.
	whoami = async () => (await this.send<Caller>("GET", "/api/v1/whoami")).value;
}
