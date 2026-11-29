import { reactRouter } from "@react-router/dev/vite";
import { defineConfig } from "vite";
import tsconfigPaths from "vite-tsconfig-paths";

// Under `npm run dev`, Vite forwards the REST API's paths to a running ilmarinend, so the app
// calls its own origin in development exactly as it does in production: no CORS. ILMARINEN_URL
// names the node (its certificate is not checked here, in development only); without it nothing
// is forwarded.
const node = process.env.ILMARINEN_URL;
const forward = node ? { target: node, secure: false, changeOrigin: false } : undefined;

export default defineConfig({
	plugins: [reactRouter(), tsconfigPaths()],
	server: {
		proxy: forward ? { "/api": forward } : {},
	},
});
