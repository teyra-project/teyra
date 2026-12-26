// Generate portable calendar data at SDK build time. No JavaScript or
// platform locale database is required by the resulting Teyra module.
// To reproduce the checked-in tables use Node 24 with ICU 78.2.
import { readFileSync, writeFileSync } from "node:fs";

const target = new URL("../std/intl/locales.te", import.meta.url);
const locales = (
  "en-US en-GB en-CA en-AU en-IN en-NZ en-IE en-ZA " +
  "ru-RU uk-UA be-BY kk-KZ uz-UZ hy-AM ka-GE az-AZ " +
  "es-ES es-MX es-AR es-CL es-CO es-US pt-BR pt-PT " +
  "fr-FR fr-CA fr-BE fr-CH it-IT de-DE de-AT de-CH nl-NL nl-BE " +
  "sv-SE da-DK nb-NO fi-FI is-IS et-EE lv-LV lt-LT " +
  "pl-PL cs-CZ sk-SK ro-RO bg-BG hu-HU sl-SI hr-HR sr-RS sr-Latn-RS " +
  "el-GR tr-TR ca-ES eu-ES gl-ES " +
  "zh-CN zh-TW zh-HK ja-JP ko-KR vi-VN th-TH id-ID ms-MY fil-PH " +
  "hi-IN bn-BD ta-IN te-IN mr-IN ur-PK " +
  "ar-EG ar-SA ar-AE he-IL fa-IR sw-KE af-ZA"
).split(" ");
const date = (day = 2, month = 0, hour = 3) => new Date(Date.UTC(2006, month, day, hour, 4, 5));
const lengths = ["long", "short", "narrow"];
const styles = ["short", "medium", "long", "full"];
const fields = new Map([
  ["day", "d"], ["month", "M"], ["year", "y"], ["weekday", "w"],
  ["hour", "H"], ["minute", "m"], ["second", "s"], ["dayPeriod", "a"],
  ["timeZoneName", "z"]
]);
const tags = new Map();
const remember = (tag, locale) => {
  if (!tags.has(tag)) tags.set(tag, locale);
};
for (const id of locales) {
  const loc = new Intl.Locale(id);
  remember(id, id);
  remember(loc.language, id);
  remember(loc.maximize().language + "-" + loc.maximize().script, id);
}
remember("no", "nb-NO");
remember("no-NO", "nb-NO");
remember("zh-Hant-HK", "zh-HK");

function data(id) {
  const loc = new Intl.Locale(id);
  const base = { calendar: "gregory", timeZone: "UTC", numberingSystem: "latn" };
  const df = options => new Intl.DateTimeFormat(id, { ...base, ...options });
  const part = (type, options) => {
    const formatter = df(options);
    return d => formatter.formatToParts(d).find(p => p.type === type)?.value;
  };
  const numeric = new Intl.NumberFormat(id, { useGrouping: false });
  const rel = new Intl.RelativeTimeFormat(id, { numeric: "auto" });
  const ampm = part("dayPeriod", { hour12: true, hour: "numeric" });
  const table = [
    id, loc.getWeekInfo().firstDay.toString(),
    Array.from({ length: 10 }, (_, i) => numeric.format(i)).join(""),
    ampm(date()), ampm(date(2, 0, 15))
  ];
  const named = (options, type, count, make) => {
    const get = part(type, options);
    return Array.from({ length: count }, (_, i) => get(make(i))).join("|");
  };
  for (const weekday of lengths)
    table.push(named({ weekday }, "weekday", 7, i => date(i + 2)));
  for (const extra of [{}, { day: "numeric" }])
    for (const month of lengths)
      table.push(named({ month, ...extra }, "month", 12, i => date(2, i)));
  table.push([-1, 0, 1].map(i => rel.format(i, "day")).join("|"));

  // Alternate literal and field segments, so that punctuation, directional
  // marks and locale-specific words are retained in formatToParts.
  function pattern(options) {
    const format = df(options);
    const resolved = format.resolvedOptions();
    return format.formatToParts(date()).map(({ type, value }) => {
      if (type === "literal") {
        if (/[~!|]/.test(value)) throw Error("reserved separator in " + value);
        return value;
      }
      if (type === "era") return "!g!";
      let key = fields.get(type);
      if (!key) throw Error("Unexpected field " + type);
      if (type === "month" && !/^\d+$/.test(value)) {
        const full = part("month", { day: "numeric", month: "long" })(date());
        key = value === full ? "MMMM" : "MMM";
      } else if (type === "hour") {
        key = { h11: "K", h12: "h", h23: "H", h24: "k" }[resolved.hourCycle];
      } else if (type === "timeZoneName" && options.timeStyle === "full") {
        key = "zz";
      } else if (type === "weekday" && options.dateStyle === "full") {
        key = "ww";
      }
      if (/^(\d{2})$/.test(value) && (value[0] === "0" || type === "year"))
        key += key;
      return "!" + key + "!";
    }).join("");
  }
  for (const dateStyle of styles) table.push(pattern({ dateStyle }));
  for (const month of ["numeric", "short", "long"]) {
    for (let mask = 0; mask < 16; mask++) {
      const options = {};
      if (mask & 1) options.day = "numeric";
      if (mask & 2) options.month = month;
      if (mask & 4) options.year = "numeric";
      if (mask & 8) options.weekday = "short";
      table.push(mask ? pattern(options) : "");
    }
  }
  const cycles = [{}, { hour12: true }, { hour12: false }];
  for (const cycle of cycles) {
    for (let mask = 0; mask < 8; mask++) {
      const options = { ...cycle };
      if (mask & 1) options.hour = "numeric";
      if (mask & 2) options.minute = "numeric";
      if (mask & 4) options.second = "numeric";
      table.push(mask ? pattern(options) : "");
    }
  }
  for (const cycle of cycles)
    for (const timeStyle of styles) table.push(pattern({ timeStyle, ...cycle }));
  // Preserve words before and after either component as well as the
  // separator. Counting parts fails when punctuation merges two literals.
  for (const dateStyle of styles) {
    const text = o => df(o).formatToParts(date()).map(p => p.value).join("");
    const both = text({ dateStyle, timeStyle: "short" });
    const pattern = both.replace(text({ dateStyle }), "!D!").replace(text({ timeStyle: "short" }), "!T!");
    if (!pattern.includes("!D!") || !pattern.includes("!T!")) throw Error(id + ": " + pattern);
    table.push(pattern);
  }
  const bc = date();
  bc.setUTCFullYear(0);
  const era = part("era", { year: "numeric", era: "short" });
  table.push(era(date()) + "|" + era(bc));
  for (const extra of [{ year: "numeric" }, { year: "numeric", day: "numeric" }])
    for (const month of lengths)
      table.push(named({ month, ...extra }, "month", 12, i => date(2, i)));
  for (const weekday of lengths)
    table.push(named({ weekday, day: "numeric", month: "numeric" }, "weekday", 7, i => date(i + 2)));
  for (const month of ["numeric", "short", "long"]) {
    for (let mask = 0; mask < 8; mask++) {
      const options = { weekday: "long" };
      if (mask & 1) options.day = "numeric";
      if (mask & 2) options.month = month;
      if (mask & 4) options.year = "numeric";
      table.push(pattern(options));
    }
  }
  for (const cycle of cycles) {
    for (let mask = 0; mask < 4; mask++) {
      const options = { ...cycle, hour: "2-digit" };
      if (mask & 1) options.minute = "2-digit";
      if (mask & 2) options.second = "2-digit";
      table.push(pattern(options));
    }
  }
  const periods = part("dayPeriod", { timeStyle: "short" });
  const labels = Array.from({ length: 24 }, (_, hour) => periods(date(2, 0, hour)));
  table.push(labels[0] && labels.some((name, h) => name !== table[h < 12 ? 3 : 4])
    ? labels.join("|") : "");
  for (const dateStyle of styles.slice(1))
    table.push(named({ dateStyle }, "month", 12, i => date(2, i)));
  table.push(named({ dateStyle: "full" }, "weekday", 7, i => date(i + 2)));
  table.push(named({ weekday: "long", day: "numeric", month: "short" }, "weekday", 7, i => date(i + 2)));
  if (table.length !== 159 || table.some(item => item == null || item.includes("~")))
    throw Error("Invalid calendar record for " + id);
  return table.join("~");
}

// Integer relative time has a small number of distinct grammatical forms.
// Group by actual rendered phrases so that forms without a numeral, such
// as an Arabic dual, are preserved too. Keep a separate selector for millions.
function relativeData(id) {
  const nf = new Intl.NumberFormat(id, { useGrouping: false });
  const digits = Array.from({ length: 10 }, (_, i) => nf.format(i)).join("");
  const formats = ["long", "short", "narrow"].map(style => ({
    fixed: new Intl.RelativeTimeFormat(id, { style }),
    auto: new Intl.RelativeTimeFormat(id, { style, numeric: "auto" })
  }));
  const units = ["second", "minute", "hour", "day", "week", "month", "quarter", "year"];
  const samples = formats.flatMap(pair => units.map(unit => ({ ...pair, unit })));
  const template = (format, count, unit) => {
    let text = "";
    for (const part of format.formatToParts(count, unit)) {
      if (part.type === "integer" || part.type === "group") {
        if (!text.endsWith("#")) text += "#";
      } else if (part.type === "literal" && !/[#~|]/.test(part.value)) {
        text += part.value;
      } else throw Error(id + " unsupported relative format part " + JSON.stringify(part));
    }
    return text;
  };
  const patterns = n => samples.flatMap(({ fixed, unit }) => [
    template(fixed, -n, unit), template(fixed, n, unit)
  ]);
  const classes = new Map();
  const forms = [];
  const index = n => {
    const row = patterns(n);
    const key = row.join("|");
    if (!classes.has(key)) {
      classes.set(key, forms.length);
      forms.push(row);
    }
    return classes.get(key);
  };
  const selector = Array.from({ length: 200 }, (_, i) => index(i));
  selector.push(index(1000000));
  for (const n of [200, 201, 202, 215, 312, 1243, 12345, 1000001, 2000000]) {
    if (index(n) !== selector[n % 1000000 === 0 ? 200 : 100 + n % 100])
      throw Error(id + ": unknown relative plural pattern at " + n);
  }
  if (forms.length > 10 || digits.length !== 10) throw Error("unexpected integer data for " + id);
  const formatter = formats[0].fixed;
  const number = formatter.formatToParts(1234567890, "day");
  const group = number.find(p => p.type === "group")?.value ?? "";
  const sizes = number.filter(p => p.type === "integer").map(p => p.value.length);
  let minimum = 4;
  while (minimum < 10 && !formatter.formatToParts(10 ** (minimum - 1), "day").some(p => p.type === "group"))
    minimum++;
  const result = [digits, group, sizes.at(-1), sizes.at(-2) ?? 3, minimum, selector.join("")];
  for (const [i, { auto, unit }] of samples.entries()) {
    const words = [-2, -1, 0, 1, 2].map(n => {
      const value = template(auto, n, unit);
      if (value === forms[selector[Math.abs(n)]][2 * i + (n < 0 ? 0 : 1)]) return "";
      return value;
    });
    result.push([...words, ...forms.flatMap(row => [row[2 * i], row[2 * i + 1]])].join("|"));
  }
  return result.join("~");
}

const file = [
  "// Generated by tools/generate-intl-locales.mjs using ICU " + process.versions.icu + ".",
  "// Keep in sync with the field offsets in std/intl.",
  "export fn localeId(tag: &string): string => match tag {",
  ...Array.from(tags, ([tag, id]) => '    "' + tag + '" => "' + id + '",'),
  '    _ => ""', "};", "",
  "export fn localeData(id: &string): string => match id {",
  ...locales.map(id => '    "' + id + '" => ' + JSON.stringify(data(id)) + ","),
  '    _ => ""', "};", "",
  "export fn relativeData(id: &string): string => match id {",
  ...locales.map(id => '    "' + id + '" => ' + JSON.stringify(relativeData(id)) + ","),
  '    _ => ""', "};", ""
].join("\n");

if (process.argv.includes("--check")) {
  if (readFileSync(target, "utf8") !== file) throw Error("Outdated Intl calendar data");
} else {
  writeFileSync(target, file);
}
