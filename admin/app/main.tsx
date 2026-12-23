//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The standalone root: the screens in Ilmarinen's own page, on its own origin.

import "@fontsource-variable/roboto/wght.css";
import { createRoot } from "react-dom/client";
import { createBrowserRouter, RouterProvider } from "react-router";
import { ApiContext, browserFetch, browserTimer, cookieEvents, copyText, EventsContext, TimerContext } from "tir-admin-ui";
import "tir-admin-ui/styles/all.css";
import { IlmarinenApi } from "./api.ts";
import { screens } from "./screens.tsx";

const root = document.getElementById("root");
if (!root) throw new Error("the page has no #root");
const router = createBrowserRouter(screens(false, copyText), { basename: import.meta.env.BASE_URL });

createRoot(root).render(
	<ApiContext value={new IlmarinenApi(browserFetch, browserTimer)}>
		<EventsContext value={cookieEvents}>
			<TimerContext value={browserTimer}>
				<RouterProvider router={router} />
			</TimerContext>
		</EventsContext>
	</ApiContext>,
);
