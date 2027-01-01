//
// Ilmarinen - The Forge
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// The cluster's settings, those every node holds alike (docs/api.md, "The cluster's settings"): the
// six as the service lists them, one opened under its row to set or to return to its default. What
// a value must be is the service's to judge: a number goes as a JSON number when one holds it
// exactly, and anything else as the text typed, so a refusal is always the service's own, shown as
// it gave it.

import { type FormEvent, useState } from "react";
import { DataTable, Messages, useAct, useApi, useConfirm, useLoad } from "tir-admin-ui";
import type { IlmarinenApi, Setting } from "./api.ts";

const shown = (value: number | string | null, none: string) => (value === null ? none : String(value));

// What a PUT sends for the text typed: a setting with a numeric default takes a number.
function valueOf(setting: Setting, typed: string): number | string {
	if (setting.default === null || !/^\d+$/.test(typed)) return typed;
	const number = Number(typed);
	return Number.isSafeInteger(number) ? number : typed;
}

export function Settings() {
	const api = useApi<IlmarinenApi>();
	const { value, error: loadError, reload } = useLoad(() => api.settings(), [api]);
	const { act, error, message, busy } = useAct(reload);
	const { ask, dialog } = useConfirm();
	const [open, setOpen] = useState<string | undefined>();

	const save = async (setting: Setting, event: FormEvent<HTMLFormElement>) => {
		event.preventDefault();
		const typed = String(new FormData(event.currentTarget).get("value") ?? "").trim();
		if (await act(() => api.setSetting(setting.name, valueOf(setting, typed)), `${setting.name} is set`)) setOpen(undefined);
	};
	const clear = (setting: Setting) =>
		ask(
			"Return to its default",
			<p>
				{setting.name} goes back to {shown(setting.default, "no value")} on every node.
			</p>,
			"Return",
			() => void act(() => api.clearSetting(setting.name), `${setting.name} holds its default`).then(done => done && setOpen(undefined)),
			false,
		);

	const editor = (setting: Setting) =>
		open !== setting.name ? null : (
			<form className="form-grid" onSubmit={event => void save(setting, event)}>
				<label className="field wide">
					Value
					<input name="value" type="text" inputMode={setting.default === null ? "url" : "numeric"} defaultValue={shown(setting.value, "")} autoFocus />
				</label>
				<p className="muted">{setting.bounds}</p>
				<div className="form-actions">
					<button type="submit" className="btn primary" disabled={busy}>
						Save
					</button>
					{setting.set && (
						<button type="button" className="btn" disabled={busy} onClick={() => clear(setting)}>
							Return to default
						</button>
					)}
					<button type="button" className="btn" onClick={() => setOpen(undefined)}>
						Cancel
					</button>
				</div>
			</form>
		);

	return (
		<div className="page">
			<div className="page-header">
				<h2>Settings</h2>
			</div>
			<p className="muted">What every node of the cluster holds alike. A change reaches every node as it lands, with no restart.</p>
			<Messages {...(loadError && { loadError })} error={error} message={message} />
			<DataTable
				label="Settings"
				columns={[
					{ key: "name", label: "Name" },
					{ key: "value", label: "Value", render: setting => shown(setting.value, "not set") },
					{ key: "default", label: "Default", render: setting => shown(setting.default, "none") },
					{ key: "set", label: "Set", render: setting => (setting.set ? "yes" : "no") },
					{ key: "bounds", label: "Bounds" },
				]}
				rows={value}
				rowKey={setting => setting.name}
				onRowClick={setting => setOpen(open === setting.name ? undefined : setting.name)}
				expanded={editor}
			/>
			{dialog}
		</div>
	);
}
