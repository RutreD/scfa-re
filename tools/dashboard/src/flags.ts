// Players' country flags, as FAF's lobby shows them: the flag-icons SVGs (MIT), since Windows browsers draw no flag emoji.
import "flag-icons/css/flag-icons.min.css";
import { h } from "./dom.ts";

/**
 * The flag of an ISO 3166 code (any case), titled with the code; null for an empty or malformed one.
 */
export function countryFlag(code: string | undefined): HTMLElement | null {
  if (typeof code !== "string" || !/^[A-Za-z]{2}$/.test(code)) return null;
  const lower = code.toLowerCase();
  return h("span", { class: `fi fi-${lower} country-flag`, title: code.toUpperCase(), role: "img", "aria-label": code.toUpperCase() });
}
