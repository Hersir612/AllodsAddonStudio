#!/usr/bin/env python3
"""Print the API documentation card for one or more library functions.

The emulator is written against `resources/apidocs/api.json`, and every batch of
work starts by reading the cards for the functions it is about. Opening the
whole database by hand is unworkable -- it is 1783 functions -- and the useful
part of a card is small: what it takes and what it answers.

    scripts/api-card.py avatar.GetInnateStats          # the whole card
    scripts/api-card.py --brief avatar.Get avatar.Set  # signature + returns

A name is matched exactly or as a `library.` prefix, so `--brief astral.` prints
every card of one library at once.
"""

import argparse
import json
import pathlib
import re
import sys

DATABASE = pathlib.Path(__file__).resolve().parent.parent / "resources/apidocs/api.json"


def cards(names, kind):
    with DATABASE.open(encoding="utf-8") as handle:
        database = json.load(handle)
    for card in database[kind]:
        qualified = card.get("qual") or card.get("name") or ""
        if any(qualified == name or qualified.startswith(name.rstrip(".") + ".")
               for name in names):
            yield qualified, card


def brief(qualified, card):
    """The signature block and everything after it, without the prose or the example."""
    body = re.sub(r"\n{3,}", "\n\n", card.get("md", ""))
    print("###", qualified)
    if summary := card.get("brief", "").strip():
        print(summary)
    # The parameters block runs to the end of the fenced snippet, and the return
    # values sit inside it -- so one match carries both.
    if found := re.search(r"--\s*параметры:?\s*\n(.*?)```", body, re.S):
        print("ПАР:", found.group(1).strip()[:1200])
    print("-" * 60)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("names", nargs="+", help="qualified names or `library.` prefixes")
    parser.add_argument("--brief", action="store_true",
                        help="print only the signature and the return values")
    parser.add_argument("--kind", default="functions",
                        choices=["functions", "events", "enums", "types", "widgetPages"],
                        help="which section of the database to search (default: functions)")
    options = parser.parse_args()

    found = False
    for qualified, card in cards(options.names, options.kind):
        found = True
        if options.brief:
            brief(qualified, card)
        else:
            print("=" * 70)
            print(card.get("md", "").strip())
    if not found:
        print("no card matches", " ".join(options.names), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
