// Set to the HTTPS origin of the deployed monoleaf analytics Worker (no path).
// Empty means disabled; installers never send statistics in this state.
// Public URL only. NEVER put the ADMIN_TOKEN or any other secret here.
export const ANALYTICS_ORIGIN = "https://monoleaf-analytics.monoleaf.workers.dev";
