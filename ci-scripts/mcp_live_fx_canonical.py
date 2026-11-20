"""The live FX oracles' canonical scene text: independent of the native writer's address order.

`TFxSet::saveData` walks a std::set<TFx*> (BUGS E27, E28), so two equal FX graphs saved by two
processes can be written in different orders, define an effect at a different first occurrence,
number stream objects differently and give a linked group's params to a different member. Used by
`mcp_live_fx_oracle.py` and, for cases whose input names effects, `mcp_live_sheet_oracle.py`.
"""

from __future__ import annotations

import re

DEFINITION = re.compile(r"<(\w+) id='(\d+)'>((?:(?!<\w+ id='\d+'>).)*?)</\1>")
REFERENCE = re.compile(r"<(\w+) id='(\d+)'/>")
LINK = re.compile(r"<paramsLinkedTo> <\w+ id='(\d+)'/> </paramsLinkedTo>")


def extract_objects(text: str) -> tuple[str, dict[str, str]]:
    """Move every stream object definition out of the text, leaving a reference in its place.

    The native stream writes an object where it first occurs (inside another effect's port,
    for one) and numbers objects in that order, so both depend on the writer's order.
    """
    objects: dict[str, str] = {}
    while found := DEFINITION.search(text):
        tag, identity, body = found.groups()
        objects[identity] = f"<{tag}> {body.strip()} </{tag}>"
        text = text[: found.start()] + f"<{tag} id='{identity}'/>" + text[found.end() :]
    return text, objects


def stable_names(text: str, objects: dict[str, str]) -> dict[str, str]:
    """A name per object id: its type and fxId, else its place in a walk of the references."""
    names: dict[str, str] = {}
    pending = [found.group(2) for found in REFERENCE.finditer(text)]
    while pending:
        identity = pending.pop(0)
        if identity in names or identity not in objects:
            continue
        body = objects[identity]
        fx_id = re.findall(r"<fxId> (\S+) </fxId>", body)
        tag = body[1 : body.index(">")]
        own = fx_id[-1] if fx_id and fx_id[-1] != '""' else f"#{len(names)}"
        names[identity] = f"{tag}:{own}"
        pending.extend(found.group(2) for found in REFERENCE.finditer(body))
    return names


def shared_params(objects: dict[str, str]) -> dict[str, str]:
    """Each linked member's params and group, written alike whichever member held them.

    The native writer gives the params to the member it writes first and a paramsLinkedTo
    reference to the others.
    """
    roots: dict[str, str] = {}
    for identity in objects:
        root, seen = identity, set()
        while (link := LINK.search(objects.get(root, ""))) and root not in seen:
            seen.add(root)
            root = link.group(1)
        roots[identity] = root
    groups: dict[str, list[str]] = {}
    for identity, root in roots.items():
        groups.setdefault(root, []).append(identity)
    result = {}
    for root, members in groups.items():
        params = re.search(r"<params>.*?</params>", objects.get(root, ""))
        for identity in members if len(members) > 1 else []:
            result[identity] = f"{params.group(0) if params else ''} <ring/>"
    return result


def sort_blocks(text: str, section: str) -> str:
    """Sort the fxnode blocks of one graph section, which the writer orders by address."""
    match = re.search(rf"<{section}>(.*?)</{section}>", text)
    if not match:
        return text
    blocks = sorted(re.findall(r"<fxnode>.*?</fxnode>", match.group(1)))
    return text[: match.start(1)] + " ".join(blocks) + text[match.end(1) :]


def sorted_internal(text: str) -> str:
    """Return canonical text independent of the native writer's address order.

    `TFxSet::saveData` walks a std::set<TFx*> (BUGS E27, E28), so two equal graphs can be
    written in different orders, define an effect at a different first occurrence, number
    stream objects differently and give a linked group's params to a different member. The
    definitions are moved into a table named by type and fxId, linked members share their
    params and the internal and terminal sections are sorted; every reference is kept.
    """
    reduced, objects = extract_objects(text)
    names = stable_names(reduced, objects)
    shared = shared_params(objects)
    for identity, params in shared.items():
        body = re.sub(r"<params>.*?</params>", "", objects[identity], count=1)
        objects[identity] = re.sub(r"\s+", " ", LINK.sub("", body)) + " " + params

    def rename(value: str) -> str:
        return REFERENCE.sub(lambda found: f"<{names.get(found.group(2), found.group(2))}/>", value)

    reduced = sort_blocks(sort_blocks(rename(reduced), "internal"), "terminal")
    table = sorted(f"{names.get(key, key)} = {rename(body)}" for key, body in objects.items())
    return reduced + " || " + " | ".join(table)
