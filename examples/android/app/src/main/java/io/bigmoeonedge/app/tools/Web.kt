package io.bigmoeonedge.app.tools

import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.Inet6Address
import java.net.InetAddress
import java.net.URL
import java.net.URLDecoder
import java.net.URLEncoder
import java.nio.charset.Charset
import java.util.Locale

/**
 * DarkProof: the web tools, in plain Java networking so the parsers run in JVM unit tests too.
 * Search runs on the provider the person chose (DuckDuckGo's HTML page by default: no key, no
 * account; or Brave Search, Tavily, or their own SearXNG), falling back to DuckDuckGo and then to
 * Wikipedia's search when it answers nothing. Every request follows redirects itself so that no hop
 * reaches this phone or its local network (a SearXNG server the person named is the one exception).
 */
object Web {
    const val UA =
        "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/137.0.0.0 Mobile Safari/537.36"
    private const val PAGE_LIMIT = 3_000_000
    private const val MAX_REDIRECTS = 5

    data class Hit(val title: String, val url: String, val snippet: String)

    class Page(val code: Int, val type: String, val body: String, val url: String)

    data class SearchConfig(
        val provider: String = ToolPrefs.DUCKDUCKGO,
        val braveKey: String = "",
        val tavilyKey: String = "",
        val searxUrl: String = "",
    )

    /** One request; [allowHost] is a private host the person named themselves (their SearXNG);
     *  [hostAllowed], when set, must accept every hop (a custom tool's approved hosts). */
    data class Request(
        val url: String,
        val method: String = "GET",
        val body: String? = null,
        val contentType: String = "application/json",
        val headers: Map<String, String> = emptyMap(),
        val limit: Int = PAGE_LIMIT,
        val allowHost: String? = null,
        val hostAllowed: ((String) -> Boolean)? = null,
        val browser: Boolean = false, // an HTML page or search: send browser navigation headers
    )

    fun search(query: String, maxResults: Int, cfg: SearchConfig = SearchConfig()): ToolResult {
        val q = query.trim()
        if (q.isEmpty()) return ToolResult(false, "Error: the query is empty.")
        val n = maxResults.coerceIn(1, 10)
        val notes = ArrayList<String>()
        val chosen: Pair<String, () -> List<Hit>>? = when (cfg.provider) {
            ToolPrefs.BRAVE -> "Brave Search" to { paceSearch(); brave(q, n, cfg.braveKey) }
            ToolPrefs.TAVILY -> "Tavily" to { paceSearch(); tavily(q, n, cfg.tavilyKey) }
            ToolPrefs.SEARXNG -> "SearXNG" to { paceSearch(); searx(q, cfg.searxUrl) }
            ToolPrefs.BING -> "Bing" to { bing(q) }
            ToolPrefs.YAHOO -> "Yahoo" to { yahoo(q) }
            ToolPrefs.BRAVE_WEB -> "Brave Web" to { braveWeb(q) }
            ToolPrefs.STARTPAGE -> "Startpage" to { startpage(q) }
            ToolPrefs.GOOGLE -> "Google" to { google(q) }
            else -> null
        }
        val freeWeb = listOf(
            ToolPrefs.DUCKDUCKGO to ("DuckDuckGo" to { duckDuckGo(q) }),
            ToolPrefs.BING to ("Bing" to { bing(q) }),
            ToolPrefs.YAHOO to ("Yahoo" to { yahoo(q) }),
            ToolPrefs.BRAVE_WEB to ("Brave Web" to { braveWeb(q) }),
            ToolPrefs.STARTPAGE to ("Startpage" to { startpage(q) }),
            ToolPrefs.GOOGLE to ("Google" to { google(q) }),
        )
        val tries = listOfNotNull(chosen) +
            freeWeb.filter { it.first != cfg.provider || it.first == ToolPrefs.DUCKDUCKGO }.map { it.second } +
            listOf("Wikipedia" to { paceSearch(); wikipedia(q) })
        for ((name, run) in tries) {
            val hits = try {
                run()
            } catch (t: Throwable) {
                notes += "$name failed: ${t.message ?: t.javaClass.simpleName}"
                continue
            }
            if (hits.isNotEmpty()) return ToolResult(true, format(hits.take(n), name, notes))
            notes += "$name found nothing"
        }
        return ToolResult(false, "No results (${notes.joinToString("; ")}). Try other words.")
    }

    internal fun format(hits: List<Hit>, source: String, notes: List<String> = emptyList()): String = buildString {
        append("Results from ").append(source)
        if (notes.isNotEmpty()) append(" (").append(notes.joinToString("; ")).append(")")
        append(":\n")
        hits.forEachIndexed { i, h ->
            append(i + 1).append(". ").append(h.title).append('\n')
            append("   ").append(h.url).append('\n')
            if (h.snippet.isNotEmpty()) append("   ").append(h.snippet).append('\n')
        }
    }.trimEnd()

    private fun blocked(code: Int) = code == 202 || code >= 400

    private fun duckDuckGo(q: String): List<Hit> {
        paceSearch()
        var why = ""
        try {
            val p = request(
                Request(
                    "https://html.duckduckgo.com/html/", method = "POST", body = "q=" + enc(q) + "&kl=us-en",
                    contentType = "application/x-www-form-urlencoded",
                    headers = mapOf("Referer" to "https://html.duckduckgo.com/", "Origin" to "https://html.duckduckgo.com"),
                    limit = 1_000_000, browser = true,
                ),
            )
            if (blocked(p.code)) {
                why = "HTTP ${p.code}"
            } else {
                val hits = parseDuckDuckGo(p.body)
                if (hits.isNotEmpty()) return hits
            }
        } catch (t: IOException) {
            why = t.message ?: t.javaClass.simpleName
        }
        // Blocked or empty: try the lighter Lite page.
        paceSearch()
        val p = request(
            Request(
                "https://lite.duckduckgo.com/lite/", method = "POST", body = "q=" + enc(q),
                contentType = "application/x-www-form-urlencoded",
                headers = mapOf("Referer" to "https://lite.duckduckgo.com/", "Origin" to "https://lite.duckduckgo.com"),
                limit = 1_000_000, browser = true,
            ),
        )
        if (blocked(p.code)) throw IOException("HTTP ${p.code}" + if (why.isEmpty()) "" else " (html: $why)")
        return parseDuckDuckGoLite(p.body)
    }

    private fun htmlSearch(url: String, parse: (String) -> List<Hit>): List<Hit> {
        paceSearch()
        val p = request(Request(url, limit = 1_500_000, browser = true))
        if (blocked(p.code)) throw IOException("HTTP ${p.code}")
        return parse(p.body)
    }

    private fun bing(q: String) = htmlSearch("https://www.bing.com/search?q=" + enc(q), ::parseBing)

    private fun yahoo(q: String) = htmlSearch("https://search.yahoo.com/search?p=" + enc(q), ::parseYahoo)

    private fun braveWeb(q: String) = htmlSearch("https://search.brave.com/search?q=" + enc(q) + "&source=web", ::parseBraveWeb)

    private fun google(q: String) = htmlSearch("https://www.google.com/search?q=" + enc(q) + "&hl=en&gl=us&gbv=1", ::parseGoogle)

    private fun startpage(q: String): List<Hit> {
        paceSearch()
        val p = request(
            Request(
                "https://www.startpage.com/sp/search", method = "POST",
                body = "query=" + enc(q) + "&cat=web&language=english", contentType = "application/x-www-form-urlencoded",
                headers = mapOf("Referer" to "https://www.startpage.com/", "Origin" to "https://www.startpage.com"),
                limit = 1_500_000, browser = true,
            ),
        )
        if (blocked(p.code)) throw IOException("HTTP ${p.code}")
        return parseStartpage(p.body)
    }

    private val ddgLink = Regex("""<a[^>]+class="result__a"[^>]+href="([^"]+)"[^>]*>(.*?)</a>""", RegexOption.DOT_MATCHES_ALL)
    private val ddgSnippet = Regex("""class="result__snippet"[^>]*>(.*?)</a>""", RegexOption.DOT_MATCHES_ALL)

    internal fun parseDuckDuckGo(html: String): List<Hit> {
        val links = ddgLink.findAll(html).toList()
        val out = ArrayList<Hit>()
        for ((i, m) in links.withIndex()) {
            val end = if (i + 1 < links.size) links[i + 1].range.first else html.length
            val snippet = ddgSnippet.find(html.substring(m.range.last + 1, end))?.groupValues?.get(1)?.let(::inline).orEmpty()
            val url = ddgTarget(decodeEntities(m.groupValues[1])) ?: continue
            if (url.contains("duckduckgo.com/y.js")) continue // an advert
            if (out.any { it.url == url }) continue
            out += Hit(inline(m.groupValues[2]), url, snippet)
        }
        return out
    }

    /** The result's own URL, out of DuckDuckGo's redirect (`//duckduckgo.com/l/?uddg=<url>&...`). */
    private fun ddgTarget(href: String): String? {
        val h = if (href.startsWith("//")) "https:$href" else href
        val q = h.substringAfter('?', "")
        for (pair in q.split('&')) {
            if (pair.startsWith("uddg=")) return URLDecoder.decode(pair.substring(5), "UTF-8").takeIf { it.startsWith("http") }
        }
        return h.takeIf { it.startsWith("http") && !it.contains("duckduckgo.com/l/") }
    }

    // ---------------------------------------------------------------- more search engines

    // Waits so that search requests are 1-6 random seconds apart.
    private val paceLock = Any()
    private var paceAny = false
    private var paceLast = 0L

    internal fun paceSearch() {
        synchronized(paceLock) {
            if (paceAny) {
                val gap = (1000..6000).random().toLong()
                val elapsed = System.nanoTime() / 1_000_000 - paceLast
                if (elapsed < gap) Thread.sleep(gap - elapsed)
            }
            paceLast = System.nanoTime() / 1_000_000
            paceAny = true
        }
    }

    private fun base64UrlDecode(s: String): String {
        val t = s.replace('-', '+').replace('_', '/').trimEnd('=')
        return runCatching { String(java.util.Base64.getDecoder().decode(t + "=".repeat((4 - t.length % 4) % 4)), Charsets.UTF_8) }
            .getOrDefault("")
    }

    /** The value of a query parameter in a URL or query string (null if absent). */
    private fun queryParam(s: String, name: String): String? {
        val query = if (s.contains('?')) s.substringAfter('?') else s
        for (pair in query.split('&')) {
            if (pair.startsWith("$name=")) return runCatching { URLDecoder.decode(pair.substring(name.length + 1), "UTF-8") }.getOrNull()
        }
        return null
    }

    private fun addHit(out: MutableList<Hit>, title: String, url: String, snippet: String) {
        if (!url.startsWith("http://") && !url.startsWith("https://")) return
        if (title.isEmpty()) return
        if (out.any { it.url == url }) return
        out += Hit(title, url, snippet)
    }

    private fun tagStart(html: String, at: Int): Int = html.lastIndexOf('<', at).takeIf { it >= 0 } ?: at

    private fun attrValue(tag: String, name: String): String {
        val re = Regex("\\s" + name + "\\s*=\\s*(\"[^\"]*\"|'[^']*')", RegexOption.IGNORE_CASE)
        val v = re.find(tag)?.groupValues?.get(1) ?: return ""
        return v.substring(1, v.length - 1)
    }

    private val liteSnippet = Regex("""class=['"]result-snippet['"][^>]*>(.*?)</td>""", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))

    internal fun parseDuckDuckGoLite(html: String): List<Hit> {
        data class M(val begin: Int, val end: Int, val href: String, val text: String)
        val ms = ArrayList<M>()
        var pos = 0
        while (true) {
            pos = html.indexOf("result-link", pos)
            if (pos < 0) break
            val a = tagStart(html, pos)
            val gt = html.indexOf('>', pos)
            if (gt < 0) break
            val close = html.indexOf("</a>", gt)
            if (close < 0) break
            val tag = html.substring(a, gt + 1)
            pos = close + 4
            val head = tag.take(3).lowercase(Locale.ROOT)
            if (head != "<a " && head != "<a\t") continue
            ms += M(a, close + 4, attrValue(tag, "href"), html.substring(gt + 1, close))
        }
        val out = ArrayList<Hit>()
        for ((i, m) in ms.withIndex()) {
            val url = ddgTarget(decodeEntities(m.href)) ?: continue
            if (url.contains("duckduckgo.com/y.js")) continue // an advert
            if (url.contains("duckduckgo.com")) continue // "more info" and the like
            val end = if (i + 1 < ms.size) ms[i + 1].begin else html.length
            val snippet = liteSnippet.find(html.substring(m.end, end))?.groupValues?.get(1)?.let(::inline).orEmpty()
            addHit(out, inline(m.text), url, snippet)
        }
        return out
    }

    private fun bingTarget(hrefIn: String): String {
        val href = decodeEntities(hrefIn)
        if (href.contains("bing.com/ck/a")) {
            var u = queryParam(href, "u").orEmpty()
            if (u.startsWith("a1")) u = base64UrlDecode(u.substring(2))
            return if (u.startsWith("http")) u else ""
        }
        if (href.startsWith("/")) return ""
        return href
    }

    private val h2Re = Regex("<h2[^>]*>(.*?)</h2>", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))
    private val h3Re = Regex("<h3[^>]*>(.*?)</h3>", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))
    private val pRe = Regex("<p[^>]*>(.*?)</p>", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))

    internal fun parseBing(html: String): List<Hit> {
        val out = ArrayList<Hit>()
        val starts = ArrayList<Int>()
        var pos = 0
        while (true) {
            pos = html.indexOf("<li class=\"b_algo", pos)
            if (pos < 0) break
            starts += pos
            pos += 10
        }
        for ((i, s) in starts.withIndex()) {
            var end = if (i + 1 < starts.size) starts[i + 1] else html.length
            val liEnd = html.indexOf("</li>", s)
            if (liEnd >= 0 && liEnd < end) end = liEnd
            val block = html.substring(s, end)
            val h = h2Re.find(block) ?: continue
            val h2 = h.groupValues[1]
            val a = h2.indexOf("<a")
            if (a < 0) continue
            val gt = h2.indexOf('>', a)
            if (gt < 0) continue
            val url = bingTarget(attrValue(h2.substring(a, gt + 1), "href"))
            val snippet = pRe.find(block.substring(h.range.last + 1))?.groupValues?.get(1)?.let(::inline).orEmpty()
            addHit(out, inline(h2), url, snippet)
        }
        return out
    }

    private fun yahooTarget(hrefIn: String): String {
        val href = decodeEntities(hrefIn)
        val ru = href.indexOf("/RU=")
        if (ru >= 0 && href.contains(".yahoo.com/")) {
            var end = href.indexOf("/RK=", ru)
            if (end < 0) end = href.indexOf("/RS=", ru)
            if (end < 0) end = href.length
            val u = runCatching { URLDecoder.decode(href.substring(ru + 4, end), "UTF-8") }.getOrDefault("")
            return if (u.startsWith("http")) u else ""
        }
        return href
    }

    private val divClassRe = Regex("""<div\s+class="([^"]*)""", RegexOption.IGNORE_CASE)

    internal fun parseYahoo(html: String): List<Hit> {
        val out = ArrayList<Hit>()
        val starts = divClassRe.findAll(html)
            .filter { it.groupValues[1].split(Regex("\\s+")).contains("algo-sr") }
            .map { it.range.first }.toList()
        for ((i, s) in starts.withIndex()) {
            val end = if (i + 1 < starts.size) starts[i + 1] else html.length
            val block = html.substring(s, end)
            val h = h3Re.find(block) ?: continue
            val a = block.indexOf("<a ")
            if (a < 0 || a > h.range.first) continue
            val gt = block.indexOf('>', a)
            if (gt < 0) continue
            val url = yahooTarget(attrValue(block.substring(a, gt + 1), "href"))
            if (url.contains(".yahoo.com/") && !url.contains("/RU=") && url.contains("search.yahoo.com")) continue
            val snippet = pRe.find(block.substring(h.range.last + 1))?.groupValues?.get(1)?.let(::inline).orEmpty()
            addHit(out, inline(h.groupValues[1]), url, snippet)
        }
        return out
    }

    /** Reads a JSON string literal starting at the opening quote. */
    private fun jsonStringAt(s: String, quote: Int): String {
        val o = StringBuilder()
        var i = quote + 1
        while (i < s.length) {
            val c = s[i]
            if (c == '"') break
            if (c == '\\' && i + 1 < s.length) {
                val e = s[i + 1]
                i++
                if (e == 'u' && i + 4 < s.length) {
                    s.substring(i + 1, i + 5).toIntOrNull(16)?.let { cp -> codePoint(cp)?.let(o::append) }
                    i += 4
                } else if (e == 'n' || e == 't' || e == 'r') {
                    o.append(' ')
                } else {
                    o.append(e)
                }
            } else {
                o.append(c)
            }
            i++
        }
        return o.toString()
    }

    private val spLinkRe = Regex("""<a[^>]+class="[^"]*result-link[^"]*"[^>]*>""", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))
    private val spDescRe = Regex("""class="[^"]*w-gl__description[^"]*"[^>]*>(.*?)</p>""", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))

    internal fun parseStartpage(html: String): List<Hit> {
        val out = ArrayList<Hit>()
        // The results page carries them as JSON: {"clickUrl":"...","title":"...","description":"..."}.
        val marker = "\"clickUrl\":\""
        var pos = 0
        while (true) {
            pos = html.indexOf(marker, pos)
            if (pos < 0) break
            val q = pos + marker.length - 1
            val url = jsonStringAt(html, q)
            val next = html.indexOf(marker, q + 1)
            val limit = if (next < 0) html.length else next
            fun field(key: String): String {
                val k = html.indexOf(key, q)
                if (k < 0 || k >= limit) return ""
                return jsonStringAt(html, k + key.length - 1)
            }
            addHit(out, inline(field("\"title\":\"")), url, inline(field("\"description\":\"")))
            pos = q + 1
        }
        if (out.isNotEmpty()) return out
        // Older HTML layout.
        val ms = spLinkRe.findAll(html).toList()
        for ((i, m) in ms.withIndex()) {
            val close = html.indexOf("</a>", m.range.last + 1)
            if (close < 0) break
            val end = if (i + 1 < ms.size) ms[i + 1].range.first else html.length
            val snippet = if (end > close) spDescRe.find(html.substring(close, end))?.groupValues?.get(1)?.let(::inline).orEmpty() else ""
            addHit(out, inline(html.substring(m.range.last + 1, close)), decodeEntities(attrValue(m.value, "href")), snippet)
        }
        return out
    }

    private val braveTitleRe = Regex("""class="[^"]*(?:search-snippet-title|title)[^"]*"[^>]*>(.*?)</""", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))
    private val braveDescRe = Regex("""class="[^"]*(?:snippet-description|generic-snippet)[^"]*"[^>]*>(.*?)</(?:div|p)>""", setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL))

    internal fun parseBraveWeb(html: String): List<Hit> {
        val out = ArrayList<Hit>()
        val starts = ArrayList<Int>()
        var pos = 0
        while (true) {
            pos = html.indexOf("data-type=\"web\"", pos)
            if (pos < 0) break
            starts += tagStart(html, pos)
            pos += 5
        }
        for ((i, s) in starts.withIndex()) {
            val end = if (i + 1 < starts.size) starts[i + 1] else html.length
            val block = html.substring(s, end)
            val gt = block.indexOf('>')
            if (gt < 0) continue
            var url = ""
            val a = block.indexOf("<a ")
            if (a >= 0) {
                val agt = block.indexOf('>', a)
                if (agt >= 0) url = decodeEntities(attrValue(block.substring(a, agt + 1), "href"))
            }
            if (url.isEmpty()) url = decodeEntities(attrValue(block.substring(0, gt + 1), "href"))
            val title = braveTitleRe.find(block)?.groupValues?.get(1)?.let(::inline).orEmpty()
            val snippet = braveDescRe.find(block)?.groupValues?.get(1)?.let(::inline).orEmpty()
            addHit(out, title, url, snippet)
        }
        return out
    }

    private fun googleTarget(hrefIn: String): String {
        val href = decodeEntities(hrefIn)
        if (href.startsWith("/url?") || href.contains("google.com/url?")) {
            var u = queryParam(href, "q").orEmpty()
            if (u.isEmpty()) u = queryParam(href, "url").orEmpty()
            return if (u.startsWith("http")) u else ""
        }
        if (!href.startsWith("http")) return ""
        if (href.contains("://www.google.") || href.contains("://google.") || href.contains("accounts.google.") ||
            href.contains("support.google.") || href.contains("webcache.googleusercontent.")
        ) return ""
        return href
    }

    private val gAnchorRe = Regex("""<a\s[^>]*href="([^"]+)"[^>]*>""", RegexOption.IGNORE_CASE)
    private val gRoleRe = Regex("""role="link""", RegexOption.IGNORE_CASE)

    internal fun parseGoogle(html: String): List<Hit> {
        data class M(val begin: Int, val end: Int, val href: String, val title: String)
        val ms = ArrayList<M>()
        for (m in gAnchorRe.findAll(html)) {
            val e = m.range.last + 1
            val close = html.indexOf("</a>", e)
            if (close < 0) break
            val inner = html.substring(e, close)
            var title = ""
            val h3 = inner.indexOf("<h3")
            if (h3 >= 0) {
                val gt = inner.indexOf('>', h3)
                val h3e = inner.indexOf("</h3>", h3)
                if (gt >= 0 && h3e > gt) title = inline(inner.substring(gt + 1, h3e))
            } else if (gRoleRe.containsMatchIn(m.value)) {
                // Mobile layout: the title is in a div/span inside the link.
                title = inline(inner)
            }
            if (title.isEmpty()) continue
            ms += M(m.range.first, close + 4, m.groupValues[1], title)
        }
        val out = ArrayList<Hit>()
        for ((i, m) in ms.withIndex()) {
            val url = googleTarget(m.href)
            if (url.isEmpty()) continue
            val end = if (i + 1 < ms.size) ms[i + 1].begin else html.length
            val snippet = if (end > m.end) inline(html.substring(m.end, minOf(end, m.end + 3000))) else ""
            addHit(out, m.title, url, snippet)
        }
        return out
    }

    private fun brave(q: String, n: Int, key: String): List<Hit> {
        if (key.isBlank()) throw IOException("no Brave Search API key in Settings > Tools")
        val p = request(
            Request(
                "https://api.search.brave.com/res/v1/web/search?count=$n&q=" + enc(q),
                headers = mapOf("Accept" to "application/json", "X-Subscription-Token" to key),
                limit = 1_000_000,
            ),
        )
        if (p.code >= 400) throw IOException("HTTP ${p.code}")
        return parseBrave(p.body)
    }

    internal fun parseBrave(body: String): List<Hit> =
        hits(JSONObject(body).optJSONObject("web")?.optJSONArray("results"), "description")

    private fun tavily(q: String, n: Int, key: String): List<Hit> {
        if (key.isBlank()) throw IOException("no Tavily API key in Settings > Tools")
        val body = JSONObject().put("query", q).put("max_results", n).put("search_depth", "basic").toString()
        val p = request(
            Request(
                "https://api.tavily.com/search", method = "POST", body = body,
                headers = mapOf("Authorization" to "Bearer $key", "Accept" to "application/json"), limit = 1_000_000,
            ),
        )
        if (p.code >= 400) throw IOException("HTTP ${p.code}")
        return parseTavily(p.body)
    }

    internal fun parseTavily(body: String): List<Hit> = hits(JSONObject(body).optJSONArray("results"), "content")

    private fun searx(q: String, base: String): List<Hit> {
        val b = base.trim().trimEnd('/')
        if (b.isEmpty()) throw IOException("no SearXNG address in Settings > Tools")
        val host = runCatching { URL(b).host }.getOrNull() ?: throw IOException("the SearXNG address is not a URL")
        val p = request(Request("$b/search?format=json&q=" + enc(q), headers = mapOf("Accept" to "application/json"), limit = 1_000_000, allowHost = host))
        if (p.code >= 400) throw IOException("HTTP ${p.code} (is format=json enabled on the server?)")
        return parseSearx(p.body)
    }

    internal fun parseSearx(body: String): List<Hit> = hits(JSONObject(body).optJSONArray("results"), "content")

    private fun hits(arr: JSONArray?, snippetKey: String): List<Hit> {
        if (arr == null) return emptyList()
        val out = ArrayList<Hit>()
        for (i in 0 until arr.length()) {
            val o = arr.optJSONObject(i) ?: continue
            val url = o.optString("url")
            if (!url.startsWith("http") || out.any { it.url == url }) continue
            out += Hit(inline(o.optString("title")), url, inline(o.optString(snippetKey)).take(400))
        }
        return out
    }

    private fun wikipedia(q: String): List<Hit> {
        val lang = Locale.getDefault().language.takeIf { it.length == 2 } ?: "en"
        val hits = wikipediaIn("en", q)
        return if (hits.isEmpty() && lang != "en") wikipediaIn(lang, q) else hits
    }

    private fun wikipediaIn(lang: String, q: String): List<Hit> {
        val p = request(Request("https://$lang.wikipedia.org/w/api.php?action=query&list=search&format=json&srlimit=8&srsearch=" + enc(q), limit = 500_000))
        val arr = JSONObject(p.body).optJSONObject("query")?.optJSONArray("search") ?: return emptyList()
        return (0 until arr.length()).map { i ->
            val o = arr.getJSONObject(i)
            val title = o.optString("title")
            Hit("$title - Wikipedia", "https://$lang.wikipedia.org/wiki/" + enc(title.replace(' ', '_')), inline(o.optString("snippet")))
        }
    }

    fun fetch(url: String, maxChars: Int): ToolResult {
        val u = runCatching { URL(url.trim()) }.getOrNull() ?: return ToolResult(false, "Error: not a URL: $url")
        if (u.protocol != "http" && u.protocol != "https") return ToolResult(false, "Error: only http and https pages are read.")
        val p = request(Request(u.toString(), browser = true))
        if (p.code >= 400) return ToolResult(false, "Error: HTTP ${p.code} from ${p.url}")
        val type = p.type.lowercase(Locale.ROOT)
        val (title, text) = when {
            type.contains("html") || (type.isEmpty() && p.body.trimStart().startsWith("<")) -> htmlToText(p.body)
            type.startsWith("text/") || type.contains("json") || type.contains("xml") -> "" to p.body.trim()
            else -> return ToolResult(false, "Error: ${p.url} is ${type.ifEmpty { "not text" }}, which web_fetch does not read.")
        }
        val n = maxChars.coerceIn(500, 10_000)
        val cut = if (text.length > n) text.take(n) + "\n[... cut at $n of ${text.length} characters]" else text
        return ToolResult(true, buildString {
            if (title.isNotEmpty()) append("Title: ").append(title).append('\n')
            append("URL: ").append(p.url).append("\n\n").append(cut.ifEmpty { "(the page has no text)" })
        })
    }

    /** A GET of [url], refusing this device and its network. */
    fun get(url: String, limit: Int = PAGE_LIMIT): Page = request(Request(url, limit = limit))

    /** A request that follows redirects itself, refusing any hop to this device or its network. */
    fun request(r: Request): Page {
        var url = URL(r.url)
        var method = r.method
        var body = r.body
        for (hop in 0..MAX_REDIRECTS) {
            if (url.protocol != "http" && url.protocol != "https") throw IOException("only http and https are fetched")
            if (!(r.allowHost != null && url.host.equals(r.allowHost, ignoreCase = true)) && !isPublicHost(url.host)) {
                throw IOException("${url.host} is on this device or the local network, which is not read")
            }
            if (r.hostAllowed != null && !r.hostAllowed.invoke(url.host)) throw IOException("${url.host} is not an approved host")
            val sent = body
            val c = (url.openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = false
                connectTimeout = 10_000
                readTimeout = 20_000
                requestMethod = method
                setRequestProperty("User-Agent", UA)
                setRequestProperty("Accept", "text/html,application/xhtml+xml,application/json;q=0.9,text/plain;q=0.8,*/*;q=0.5")
                setRequestProperty("Accept-Language", Locale.getDefault().toLanguageTag() + ",en;q=0.8")
                if (r.browser) {
                    fun has(name: String) = r.headers.keys.any { it.equals(name, ignoreCase = true) }
                    setRequestProperty("Accept-Language", "en-US,en;q=0.9")
                    if (!has("Upgrade-Insecure-Requests")) setRequestProperty("Upgrade-Insecure-Requests", "1")
                    if (!has("Sec-Fetch-Dest")) setRequestProperty("Sec-Fetch-Dest", "document")
                    if (!has("Sec-Fetch-Mode")) setRequestProperty("Sec-Fetch-Mode", "navigate")
                    if (!has("Sec-Fetch-Site")) setRequestProperty("Sec-Fetch-Site", if (has("Referer")) "same-origin" else "none")
                    if (!has("Sec-Fetch-User")) setRequestProperty("Sec-Fetch-User", "?1")
                }
                r.headers.forEach { (k, v) -> setRequestProperty(k, v) }
                if (sent != null) {
                    doOutput = true
                    setRequestProperty("Content-Type", r.contentType)
                }
            }
            try {
                if (sent != null) c.outputStream.use { it.write(sent.toByteArray(Charsets.UTF_8)) }
                val code = c.responseCode
                if (code in 300..399) {
                    val loc = c.getHeaderField("Location") ?: throw IOException("HTTP $code without a Location")
                    url = URL(url, loc)
                    if (code != 307 && code != 308) {
                        method = "GET"
                        body = null
                    }
                    continue
                }
                val type = c.contentType.orEmpty()
                val stream = (if (code >= 400) c.errorStream else c.inputStream) ?: return Page(code, type, "", url.toString())
                val bytes = stream.use { readCapped(it, r.limit) }
                return Page(code, type, String(bytes, charsetOf(type, bytes)), url.toString())
            } finally {
                c.disconnect()
            }
        }
        throw IOException("more than $MAX_REDIRECTS redirects")
    }

    internal fun isPublicHost(host: String): Boolean {
        if (host.isEmpty() || host.equals("localhost", ignoreCase = true)) return false
        val addrs = runCatching { InetAddress.getAllByName(host) }.getOrElse { return true } // the connect will say it
        return addrs.none { a ->
            a.isLoopbackAddress || a.isAnyLocalAddress || a.isLinkLocalAddress || a.isSiteLocalAddress || a.isMulticastAddress ||
                (a is Inet6Address && (a.address[0].toInt() and 0xfe) == 0xfc) || // fc00::/7, unique local
                (a.address.size == 4 && (a.address[0].toInt() and 0xff) == 100 && (a.address[1].toInt() and 0xc0) == 64) // 100.64/10
        }
    }

    private fun readCapped(input: InputStream, limit: Int): ByteArray {
        val out = ByteArrayOutputStream()
        val buf = ByteArray(16_384)
        while (out.size() < limit) {
            val n = input.read(buf, 0, minOf(buf.size, limit - out.size()))
            if (n < 0) break
            out.write(buf, 0, n)
        }
        return out.toByteArray()
    }

    private fun charsetOf(type: String, bytes: ByteArray): Charset {
        val named = Regex("charset=([\\w.:-]+)", RegexOption.IGNORE_CASE).find(type)?.groupValues?.get(1)
            ?: Regex("<meta[^>]+charset=[\"']?([\\w.:-]+)", RegexOption.IGNORE_CASE)
                .find(String(bytes, 0, minOf(bytes.size, 4096), Charsets.ISO_8859_1))?.groupValues?.get(1)
        return named?.let { runCatching { Charset.forName(it) }.getOrNull() } ?: Charsets.UTF_8
    }

    private val ic = setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL)
    private val titleRe = Regex("<title[^>]*>(.*?)</title>", ic)
    private val mainRe = Regex("<(main|article)\\b[^>]*>(.*?)</\\1\\s*>", ic)
    private val commentRe = Regex("<!--.*?-->", RegexOption.DOT_MATCHES_ALL)
    private val dropRe = Regex(
        "<(script|style|noscript|svg|template|iframe|head|nav|footer|aside|form|button|select|canvas)\\b[^>]*>.*?</\\1\\s*>", ic,
    )
    private val breakRe = Regex(
        "<(br|hr|/p|/div|/li|/h[1-6]|/tr|/section|/article|/header|/blockquote|/pre|/table|/ul|/ol|/dd|/dt)\\b[^>]*>",
        RegexOption.IGNORE_CASE,
    )
    private val itemRe = Regex("<li\\b[^>]*>", RegexOption.IGNORE_CASE)
    private val headRe = Regex("<h[1-6]\\b[^>]*>", RegexOption.IGNORE_CASE)
    private val cellRe = Regex("</t[dh]\\s*>", RegexOption.IGNORE_CASE)
    private val tagRe = Regex("<[^>]+>")
    private val spaceRe = Regex("[ \\t\\u00A0\\u200B]+")

    /** A page's title and its readable text: the main part when it marks one, without scripts, menus and footers. */
    internal fun htmlToText(html: String): Pair<String, String> {
        val title = titleRe.find(html)?.groupValues?.get(1)?.let(::inline).orEmpty()
        var s = commentRe.replace(html, " ")
        mainRe.find(s)?.groupValues?.get(2)?.let { if (it.length > 500) s = it }
        s = dropRe.replace(s, " ")
        s = breakRe.replace(s, "\n")
        s = itemRe.replace(s, "\n- ")
        s = headRe.replace(s, "\n\n")
        s = cellRe.replace(s, " | ")
        s = tagRe.replace(s, " ")
        s = decodeEntities(s)
        val lines = s.lines().map { spaceRe.replace(it, " ").trim() }
        val out = StringBuilder()
        var blank = 0
        for (l in lines) {
            if (l.isEmpty() || l == "-" || l == "|") {
                blank++
                continue
            }
            if (out.isNotEmpty()) out.append(if (blank > 1) "\n\n" else "\n")
            out.append(l)
            blank = 0
        }
        return title to out.toString()
    }

    /** A fragment of HTML (a title, a snippet) as one line of text. */
    internal fun inline(html: String): String = spaceRe.replace(decodeEntities(tagRe.replace(html, "")).replace('\n', ' '), " ").trim()

    private val entityRe = Regex("&(#[0-9]{1,7}|#[xX][0-9a-fA-F]{1,6}|[a-zA-Z]{2,8});")
    private val named = mapOf(
        "amp" to "&", "lt" to "<", "gt" to ">", "quot" to "\"", "apos" to "'", "nbsp" to " ", "ndash" to "–", "mdash" to "—",
        "hellip" to "…", "lsquo" to "‘", "rsquo" to "’", "ldquo" to "“", "rdquo" to "”", "laquo" to "«", "raquo" to "»",
        "copy" to "©", "reg" to "®", "trade" to "™", "deg" to "°", "middot" to "·", "bull" to "•", "euro" to "€", "pound" to "£",
        "times" to "×", "eacute" to "é", "egrave" to "è", "aacute" to "á", "oacute" to "ó", "uuml" to "ü", "ouml" to "ö", "auml" to "ä",
    )

    internal fun decodeEntities(s: String): String = entityRe.replace(s) { m ->
        val e = m.groupValues[1]
        when {
            e.startsWith("#x") || e.startsWith("#X") -> e.substring(2).toIntOrNull(16)?.let(::codePoint)
            e.startsWith("#") -> e.substring(1).toIntOrNull()?.let(::codePoint)
            else -> named[e]
        } ?: m.value
    }

    private fun codePoint(c: Int): String? = if (Character.isValidCodePoint(c) && c != 0) String(Character.toChars(c)) else null

    private fun enc(s: String) = URLEncoder.encode(s, "UTF-8")
}
