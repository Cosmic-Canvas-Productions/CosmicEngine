using System.Collections.Generic;
using System.Linq;
using Cosmic.Editor.UI;

namespace Workshop;

[Tool("workshop.surface","Surface Inspector")]
public sealed class Surfaces : IInspectorPanel
{
    public InspectorLayout Arrange(IReadOnlyList<InspectorSection> sections)=>new(
        sections.OrderBy(s=>s.Id=="Mesh Renderer" ? 0 : s.Id=="Mesh" ? 1 : 2)
            .Select(s=>s.Id).ToArray(),
        "Surface Inspector","Material assignments are listed before geometry and placement.");
}
