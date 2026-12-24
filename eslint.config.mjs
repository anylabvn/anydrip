const browserGlobals = Object.fromEntries(
  [
    "document",
    "window",
    "location",
    "navigator",
    "localStorage",
    "matchMedia",
    "setTimeout",
    "clearTimeout",
    "setInterval",
    "fetch",
    "URL",
    "Blob",
    "innerWidth",
    "innerHeight",
    "alert",
    "confirm",
  ].map((name) => [name, "readonly"]),
);
export default [
  {
    files: ["apps/console/**/*.js"],
    languageOptions: {
      ecmaVersion: 2022,
      sourceType: "module",
      globals: browserGlobals,
    },
    rules: { "no-undef": "error", "no-duplicate-imports": "error" },
  },
];
