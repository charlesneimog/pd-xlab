#!/usr/bin/env python3
"""Generate xlab seealso lists with classical information-retrieval algorithms.

No third-party dependencies. Python 3.9+.
See --help for examples. Input JSON is never modified.
"""

import argparse
import json
import math
import re
from collections import Counter
from pathlib import Path

# All scores except BM25 are naturally in [0, 1].
# BM25 is normalized by the highest score for each query before fusion.
WEIGHTS = {
    "tfidf": 0.30,
    "bm25": 0.20,
    "jaccard": 0.10,
    "category": 0.15,
    "family": 0.10,
    "methods": 0.05,
    "io": 0.05,
    "cooccurrence": 0.05,
}

STOP_WORDS = set("""
a an the and or of to in for on at by from with as into through is are
be can this that it its which when while if each all any using use used
object objects value values data x pd
""".split())


def tokenize(text):
    # Split camelCase, underscores, hyphens, dots and other delimiters.
    text = re.sub(r"([a-z0-9])([A-Z])", r"\1 \2", text)
    return [
        word for word in re.findall(r"[a-z][a-z0-9]*", text.lower())
        if len(word) > 1 and word not in STOP_WORDS
    ]


def strings(value):
    """Extract strings recursively from lists and dictionaries."""
    if isinstance(value, str):
        yield value
    elif isinstance(value, list):
        for item in value:
            yield from strings(item)
    elif isinstance(value, dict):
        for item in value.values():
            yield from strings(item)


def method_names(obj):
    methods = obj.get("methods", {})
    if isinstance(methods, dict):
        return {name.lower() for name in methods}
    if isinstance(methods, list):
        return {
            name.lower()
            for method in methods
            for name in [method.get("name") if isinstance(method, dict) else method]
            if isinstance(name, str)
        }
    return set()


def text_for(name, obj):
    # Deliberately ignore seealso: existing recommendations must not leak
    # into the similarity calculation.
    parts = [name, *strings(obj.get("description", ""))]
    parts.extend(sorted(method_names(obj)))
    for field in ("arguments", "methods", "inlets", "outlets"):
        parts.extend(strings(obj.get(field, [])))
    return tokenize(" ".join(parts))


def jaccard(a, b):
    return len(a & b) / len(a | b) if a and b else 0.0


def categories(obj):
    value = obj.get("category", obj.get("categories", []))
    return {s.strip().lower() for s in strings(value) if s.strip()}


def family(name):
    # x.loris.analyzer -> ("loris",)
    # x.freeze~ -> (), not ("x",)
    return tuple(name.lower().split(".")[1:-1])


def family_similarity(a, b):
    shared = 0
    for first, second in zip(a, b):
        if first != second:
            break
        shared += 1
    return shared / max(len(a), len(b)) if a and b else 0.0


def port_types(obj, field):
    ports = obj.get(field, [])
    if isinstance(ports, dict):
        # Support a single port object or a dictionary of port entries.
        ports = [ports] if "type" in ports else list(ports.values())
    if not isinstance(ports, list):
        return set()

    result = set()
    for port in ports:
        value = port.get("type", "") if isinstance(port, dict) else port
        for kind in strings(value):
            result.update(re.findall(r"[a-z][a-z0-9]*", kind.lower()))
    return result


def io_similarity(a, b):
    # Compare input to input and output to output: similar interfaces,
    # not a claim that the objects can necessarily be connected.
    scores = [
        jaccard(x, y) for x, y in zip(a, b)
        if x or y
    ]
    return sum(scores) / len(scores) if scores else 0.0


def find_objects(data, prefix):
    """Support both flat xlab JSON and {"objects": {...}}."""
    if not isinstance(data, dict):
        raise ValueError("Expected a JSON object at the root.")
    mapping = data.get("objects", data)
    if not isinstance(mapping, dict):
        raise ValueError("Expected an object dictionary under 'objects'.")

    objects = {
        name: obj for name, obj in mapping.items()
        if name.startswith(prefix) and isinstance(obj, dict)
    }
    if not objects:
        raise ValueError(f"No object names found with prefix {prefix!r}.")
    return objects


class Similarity:
    def __init__(self, objects, patch_dir=None):
        self.objects = objects
        self.names = sorted(objects)
        self.tokens = {
            name: Counter(text_for(name, obj))
            for name, obj in objects.items()
        }
        self.words = {name: set(tokens) for name, tokens in self.tokens.items()}
        self.lengths = {name: sum(v.values()) for name, v in self.tokens.items()}
        self.avg_length = max(1, sum(self.lengths.values()) / len(self.names))

        df = Counter()
        for words in self.words.values():
            df.update(words)

        n = len(self.names)
        self.idf = {word: math.log((n + 1) / (freq + 1)) + 1
                    for word, freq in df.items()}
        self.bm25_idf = {word: math.log1p((n - freq + .5) / (freq + .5))
                         for word, freq in df.items()}

        self.vectors = {
            name: self.tfidf_vector(tokens)
            for name, tokens in self.tokens.items()
        }
        self.categories = {name: categories(obj) for name, obj in objects.items()}
        self.families = {name: family(name) for name in objects}
        self.methods = {name: method_names(obj) for name, obj in objects.items()}
        self.io = {
            name: (port_types(obj, "inlets"), port_types(obj, "outlets"))
            for name, obj in objects.items()
        }

        self.patch_counts = Counter()
        self.pair_counts = Counter()
        if patch_dir is not None:
            self.load_patches(patch_dir)

        self.algorithms = [
            key for key in WEIGHTS
            if key != "cooccurrence" or self.patch_counts
        ]

    def tfidf_vector(self, tokens):
        vector = {w: (1 + math.log(count)) * self.idf[w]
                  for w, count in tokens.items()}
        norm = math.sqrt(sum(v * v for v in vector.values()))
        return {w: v / norm for w, v in vector.items()} if norm else {}

    def tfidf(self, a, b):
        first, second = self.vectors[a], self.vectors[b]
        if len(first) > len(second):
            first, second = second, first
        return min(1.0, sum(v * second.get(w, 0) for w, v in first.items()))

    def bm25(self, a, b, k1=1.5, beta=0.75):
        # Treat the documented object as the query and its candidate as
        # the document. Unlike cosine, this score is directional.
        score = 0.0
        length = self.lengths[b]
        normalization = k1 * (1 - beta + beta * length / self.avg_length)
        for word in sorted(self.words[a] & self.words[b]):
            tf = self.tokens[b][word]
            score += self.bm25_idf[word] * tf * (k1 + 1) / (tf + normalization)
        return score

    def load_patches(self, directory):
        if not directory.is_dir():
            raise ValueError(f"Patch directory not found: {directory}")
        pattern = re.compile(r"^#X obj -?\d+ -?\d+ ([^\s;]+)", re.MULTILINE)
        for path in directory.rglob("*-help.pd"):
            source = path.read_text(encoding="utf-8", errors="replace")
            found = set(pattern.findall(source))
            found.add(path.name[:-len("-help.pd")])
            # Documentation widgets occur in almost every help patch and
            # would create misleading relations to those widgets.
            found = sorted(n for n in found
                           if n in self.objects and not n.startswith("x.docs."))
            self.patch_counts.update(found)
            for i, a in enumerate(found):
                for b in found[i + 1:]:
                    self.pair_counts[a, b] += 1

    def cooccurrence(self, a, b):
        count = self.pair_counts[tuple(sorted((a, b)))]
        divisor = math.sqrt(self.patch_counts[a] * self.patch_counts[b])
        return count / divisor if divisor else 0.0

    def compare(self, a, b):
        scores = {
            "tfidf": self.tfidf(a, b),
            "bm25": self.bm25(a, b),
            "jaccard": jaccard(self.words[a], self.words[b]),
            "category": jaccard(self.categories[a], self.categories[b]),
            "family": family_similarity(self.families[a], self.families[b]),
            "methods": jaccard(self.methods[a], self.methods[b]),
            "io": io_similarity(self.io[a], self.io[b]),
        }
        if "cooccurrence" in self.algorithms:
            scores["cooccurrence"] = self.cooccurrence(a, b)
        return scores

    def rankings(self, name):
        scores = {other: self.compare(name, other)
                  for other in self.names if other != name}

        # Normalize BM25 only for combining it with other perspectives.
        maxima = {key: max((v[key] for v in scores.values()), default=0)
                  for key in self.algorithms}
        active = [key for key in self.algorithms if maxima[key] > 0]
        total = sum(WEIGHTS[key] for key in active)
        for values in scores.values():
            values["combined"] = (
                sum(WEIGHTS[k] * (values[k] / maxima[k] if k == "bm25" else values[k])
                    for k in active) / total
                if total else 0.0
            )

        rankings = {}
        for key in [*self.algorithms, "combined"]:
            # Don't invent a relationship when the score is zero.
            # Combined score resolves ties in binary categories/families.
            order = sorted(
                (n for n, v in scores.items() if v[key] > 0),
                key=lambda n: (-scores[n][key], -scores[n]["combined"], n),
            )
            rankings[key] = [
                {"object": n, "score": round(scores[n][key], 6)}
                for n in order
            ]
        return rankings


def choose(rankings, algorithm, top):
    if algorithm != "diverse":
        return [row["object"] for row in rankings.get(algorithm, [])[:top]]

    # Round robin, taking the best new candidate from each perspective.
    # Combined ranking gets the first turn; every perspective gets a turn
    # before moving to the next round.
    order = ["combined", "tfidf", "cooccurrence", "family", "methods",
             "category", "io", "bm25", "jaccard"]
    queues = {key: iter(rankings.get(key, [])) for key in order}
    result, seen = [], set()
    while len(result) < top:
        added = False
        for key in order:
            for row in queues[key]:
                name = row["object"]
                if name not in seen:
                    result.append(name)
                    seen.add(name)
                    added = True
                    break
            if len(result) >= top:
                break
        if not added:
            break
    return result


def save_json(path, data):
    path.write_text(json.dumps(data, indent=4, ensure_ascii=False) + "\n",
                    encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("json", type=Path, help="Input documentation JSON")
    parser.add_argument("--object", help="Inspect only this object's rankings")
    parser.add_argument("--top", type=int, default=8, help="Maximum suggestions (default: 8)")
    parser.add_argument("--algorithm", choices=[*WEIGHTS, "combined", "diverse"],
                        default="combined", help="Algorithm used for seealso")
    parser.add_argument("--patch-dir", type=Path, help="Enable help-patch cooccurrence")
    parser.add_argument("--prefix", default="x.", help="Object name prefix (default: x.)")
    parser.add_argument("--output", type=Path, help="Write enriched JSON to a new file")
    parser.add_argument("--report", type=Path, help="Write independent ranked lists as JSON")
    parser.add_argument("--keep-existing", action="store_true",
                        help="Preserve manually populated seealso arrays")
    args = parser.parse_args()

    if args.top < 1:
        parser.error("--top must be positive")

    destinations = [p.resolve() for p in (args.output, args.report) if p is not None]
    if args.json.resolve() in destinations or len(set(destinations)) != len(destinations):
        parser.error("Input, output and report must be different files.")

    try:
        data = json.loads(args.json.read_text(encoding="utf-8"))
        objects = find_objects(data, args.prefix)
        if args.object and args.object not in objects:
            parser.error(f"Object not found: {args.object}")
        engine = Similarity(objects, args.patch_dir)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))

    if args.algorithm == "cooccurrence" and args.algorithm not in engine.algorithms:
        parser.error("Cooccurrence requires --patch-dir with matching help patches.")

    names = [args.object] if args.object else engine.names
    report = {}
    for name in names:
        rankings = engine.rankings(name)
        selection = choose(rankings, args.algorithm, args.top)

        if args.report:
            report[name] = {key: rows[:args.top] for key, rows in rankings.items()}
            report[name]["selected"] = selection

        if args.output and not (args.keep_existing and objects[name].get("seealso")):
            objects[name]["seealso"] = selection

        if args.object or (not args.output and not args.report):
            print(f"\n{name}")
            for key, rows in rankings.items():
                print(f"  {key:14s} " + ", ".join(
                    f"{row['object']} ({row['score']:.3f})" for row in rows[:args.top]
                ))
            print(f"  selected       {', '.join(selection)}")

    if args.output:
        save_json(args.output, data)
        print(f"Wrote {args.output}")
    if args.report:
        save_json(args.report, report)
        print(f"Wrote {args.report}")


if __name__ == "__main__":
    main()
