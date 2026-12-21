pragma ComponentBehavior: Bound
import QtQml

// Take a value snapshot once. A sequence backed by a QObject property can
// re-read the entire application list during each filter or find operation.
QtObject {
    id: catalog
    required property var session
    property var snapshot: ({ rows: [], terms: [] })
    readonly property var rows: snapshot.rows
    function refresh() {
        snapshot = { rows: session ? session.catalogEntries() : [], terms: [] }
    }
    onSessionChanged: refresh()

    // Keep the Dock's order of relevance. An exact name or alias should not
    // lose to a pinned app that happens to contain the same letters.
    function fold(text: string): string {
        return text.normalize("NFKD").toLowerCase().replace(/[\s\u0300-\u036f]/g, "")
    }
    function rank(q: string, text: string): int {
        if (q.length > text.length) return -1
        const pos = text.indexOf(q)
        if (pos === 0) return q.length === text.length ? 0 : 10
        if (pos > 0) return 50 + Math.min(pos, 45)
        let first = 0, last = -1
        for (let i = 0; i < q.length; ++i) {
            last = text.indexOf(q[i], last + 1)
            if (last < 0) return -1
            if (!i) first = last
        }
        return 150 + last - first - q.length + 1
    }
    function matches(query: string, group: string): var {
        const q = fold(query)
        if (!q && group === "all") return rows
        const hits = []
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i]
            if ((group === "pin" && !row.pinned) || (group === "recent" && row.recent < 0)
                || (group === "open" && !row.open) || (group === "launch" && row.open)) continue
            let score = 0
            if (q) {
                // Build strings only for rows that are actually searched,
                // once per snapshot and shared by both search fields.
                const cache = snapshot.terms
                if (!cache[i]) {
                    const parts = row.keywords.split(" ").filter(word => !!word)
                    cache[i] = {name: fold(row.name), title: fold(row.title), words: parts.map(word => fold(word))}
                }
                const key = cache[i]
                score = rank(q, key.name)
                if (key.title !== key.name) {
                    const title = rank(q, key.title)
                    if (score < 0 || (title >= 0 && title < score)) score = title
                }
                if (score !== 0) {
                    for (const part of key.words) {
                        const alias = rank(q, part)
                        if (alias < 0) continue
                        const cost = alias === 0 ? 2 : alias + 20
                        if (score < 0 || cost < score) score = cost
                        if (score === 2) break
                    }
                }
                if (score < 0) continue
            }
            hits.push({row, score, i})
        }
        hits.sort((a,b) => a.score - b.score ||
            (group === "recent" ? a.row.recent - b.row.recent : 0) ||
            (q ? Number(b.row.open) - Number(a.row.open) : 0) || a.i - b.i)
        return hits.map(hit => hit.row)
    }
    readonly property Connections updates: Connections {
        target: catalog.session
        function onCatalogChanged() { catalog.refresh() }
    }
}
