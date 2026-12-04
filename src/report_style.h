#ifndef JOVOVICH_REPORT_STYLE_H
#define JOVOVICH_REPORT_STYLE_H
static const char report_style[] =
":root{color-scheme:light;--ink:#252d29;--muted:#69716c;--line:#dcded5;--green:#28624d;--amber:#a05a2e}"
"*{box-sizing:border-box}body{margin:0;background:#f7f6f0;color:var(--ink);font:16px/1.6 -apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif}"
"main{max-width:980px;margin:auto;padding:36px 44px 24px}header{display:flex;align-items:baseline;gap:24px;padding-bottom:24px;border-bottom:1px solid var(--line)}"
".brand{font-size:15px;letter-spacing:.2em;font-weight:750}.context{font-size:13px;color:var(--muted);overflow-wrap:anywhere}.saved{margin-left:auto;font-size:12px;color:var(--muted);white-space:nowrap}"
".hero{padding:35px 0 25px}.eyebrow{font-size:11px;letter-spacing:.15em;text-transform:uppercase;color:var(--muted);margin:0 0 8px}"
"h1{font-size:54px;line-height:1.05;letter-spacing:-.04em;margin:0 0 16px;font-weight:650}.clean{color:var(--green)}.concern{color:var(--amber)}"
".counts{font-size:14px;color:var(--muted);margin:0}.commits{font-size:12px;color:var(--muted);margin:9px 0 0;overflow-wrap:anywhere}"
".rule{border-left:2px solid #b5ba9e;padding:3px 0 3px 20px;margin:0 0 28px}.rule blockquote{margin:4px 0;font:20px/1.5 Georgia,serif;white-space:pre-wrap;overflow-wrap:anywhere}"
"article{padding:24px 0;border-top:1px solid var(--line)}.file-heading{display:flex;align-items:baseline;justify-content:space-between;gap:20px}"
"h2{font-size:15px;font-weight:600;margin:0;min-width:0;overflow-wrap:anywhere}.verdict{font-size:11px;font-weight:700;letter-spacing:.08em;white-space:nowrap}"
".signature{font:24px/1.45 Georgia,serif;margin:13px 0 17px;overflow-wrap:anywhere;white-space:pre-wrap}.fallback{font-size:12px;color:var(--muted);margin-top:-10px}"
"details{border-top:1px solid var(--line);margin-top:8px}summary{cursor:pointer;min-height:44px;padding:11px 0;font-size:13px;color:var(--muted)}"
"summary:hover{color:var(--ink)}summary:focus-visible{outline:2px solid var(--green);outline-offset:3px}details[open]>summary{color:var(--ink)}"
"pre{font:12px/1.65 ui-monospace,SFMono-Regular,Consolas,monospace;white-space:pre-wrap;overflow-wrap:anywhere;tab-size:4;margin:0 0 16px;padding:14px 16px;background:#eeefe8;border-radius:2px}"
"code{font-family:ui-monospace,SFMono-Regular,Consolas,monospace}.diff{padding:12px 0}.diff span{display:block;padding:0 16px;min-height:1.65em}.add{background:#e2eee3;color:#295a3c}.del{background:#f4e7de;color:#8e4727}.hunk{color:var(--muted)}"
".probabilities{display:flex;flex-wrap:wrap;gap:24px;margin:2px 0 12px;font-size:13px}.probabilities strong{font-variant-numeric:tabular-nums;margin-left:6px;color:var(--ink)}"
".check{font-size:13px;overflow-wrap:anywhere}.history{margin:0 0 18px}.history table{width:100%;border-collapse:collapse;font-size:12px;margin:4px 0 18px;table-layout:fixed}"
"th,td{text-align:left;vertical-align:top;padding:9px 8px 9px 0;border-bottom:1px solid var(--line);overflow-wrap:anywhere}th{font-weight:500;color:var(--muted)}th:first-child{width:36%}"
".reason{display:block;color:var(--muted);font-size:11px}.extra{margin:12px 0}.raw{font-size:11px}.footer{border-top:1px solid var(--line);padding-top:18px;margin-top:12px;display:flex;justify-content:space-between;gap:20px;flex-wrap:wrap;font-size:11px;color:var(--muted)}"
"@media(max-width:640px){main{padding:22px 20px}header{gap:7px 16px;flex-wrap:wrap;padding-bottom:18px}.saved{margin-left:0}.context{flex-basis:100%;order:3}h1{font-size:43px}.hero{padding-top:27px}.signature{font-size:21px}.rule blockquote{font-size:18px}.file-heading{gap:12px}.history table{font-size:11px}}"
"@media print{body{background:white}main{max-width:none;padding:0}.footer{break-inside:avoid}article{break-inside:avoid}}";
#endif
