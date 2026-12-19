# Materials

One table tells the game how light meets each real surface: 41 of them, from new asphalt to snow.

![Colour samples of new asphalt, concrete, brick, gravel, soil and sand, each shown dry, wet, aged and dusty. Most wet, aged and dusty values are estimates.](images/guide/materials.svg)

The table is [`data/knowledge/materials.json`](../data/knowledge/materials.json). Buildings use it today. The ground does not yet.

## Change a surface

1. Edit the table.
2. Give every number a source, or write `(estimate)`.
3. Run the check:

```
python lab/surface-graph/check-materials.py
```

---

[All the details](reference/materials.md): every field, unit, source rule and patina rule.
