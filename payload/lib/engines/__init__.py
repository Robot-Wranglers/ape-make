# engines/__init__.py: amk.engines for micropython, the engines whose workspaces answer in rows, each answer parsed into a list.
import json
import amk


# One workspace by name; an attribute is its make handle of that name.
class workspace:
    def __init__(self, name):
        self.name = name

    def __getattr__(self, verb):
        handle = getattr(amk, self.name + "." + verb)
        return lambda *args: [json.loads(line) for line in handle(*args).split("\n") if line]


# An engine is indexed by the name of a workspace.
class engine:
    def __getitem__(self, name):
        return workspace(name)


cypher = sqlite = engine()
