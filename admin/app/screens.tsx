//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The screens as one route table, for both roots: they ask the library's contexts for the service
// and do not know how it is reached. `embedded` tells the shell which of its parts the console
// draws already, and `copy` is the root's way to the clipboard.

import { Link, Outlet, type RouteObject } from "react-router";
import { AdminShell, type Copy, dannanRoutes, dannanSections, Overview, useApi, useLoad, visible } from "tir-admin-ui";
import type { IlmarinenApi } from "./api.ts";
import { Settings } from "./settings.tsx";

const SERVICE = "ilmarinen";

const SECTIONS = [
	{ to: "/", label: "Overview" },
	...dannanSections(SERVICE).map(section => ({ ...section, to: `/${section.to}` })),
	{ to: "/settings", label: "Settings", scope: `${SERVICE}:admin` },
];

// Only the sections the caller's scopes reach are shown, and none that need a scope until the
// service has said which those are.
function Layout({ embedded }: { embedded: boolean }) {
	const api = useApi<IlmarinenApi>();
	const { value: caller } = useLoad(() => api.whoami(), [api]);
	const scopes = caller?.scopes ?? [];
	return (
		<AdminShell embedded={embedded} brand="Ilmarinen" sections={visible(SECTIONS, scopes)} scopes={scopes} account={{ name: caller?.name ?? caller?.subject ?? "" }}>
			<Outlet />
		</AdminShell>
	);
}

function NotFound() {
	return (
		<div className="page">
			<div className="page-header">
				<h2>Not here</h2>
			</div>
			<p className="muted">
				There is no such page. <Link to="/">Overview</Link>
			</p>
		</div>
	);
}

export function screens(embedded: boolean, copy: Copy): RouteObject[] {
	return [
		{
			element: <Layout embedded={embedded} />,
			children: [
				{ index: true, element: <Overview service={SERVICE} copy={copy} dannan /> },
				...dannanRoutes(SERVICE, { copy }),
				{ path: "settings", element: <Settings /> },
				{ path: "*", element: <NotFound /> },
			],
		},
	];
}
