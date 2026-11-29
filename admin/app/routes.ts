import { type RouteConfig, index, route } from "@react-router/dev/routes";

export default [index("screens/Home.tsx"), route("*", "screens/NotFound.tsx")] satisfies RouteConfig;
