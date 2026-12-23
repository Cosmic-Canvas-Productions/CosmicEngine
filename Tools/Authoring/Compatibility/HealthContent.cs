using System.Text.Json;
using System.Xml;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed partial class ProjectHealth
{
    private void InspectProjectInputs()
    {
        foreach (var input in new[]{"Assets/Game.scene.json","Game.csproj","API/Cosmic.dll","Scenes","Scripts"})
            if (!names.Contains(input)) Issue(input,"Game.cosmicproject","Required input is missing.");
        foreach (var file in files.Where(f=>f.Role==FileRole.Shared && !f.Directory &&
            Path.GetExtension(f.Path).ToLowerInvariant() is ".csproj" or ".targets" or ".props"))
        {
            cancel.ThrowIfCancellationRequested();
            try
            {
                string location=ProjectInspection.Source(root,file.Path);
                using var stream=Metadata.Read(location,1<<20);
                Require((metadataBudget-=stream.Length)>=0,"Inspection reached the metadata budget.");
                // Treat MSBuild as data. Never load an evaluated project, SDK
                // resolver, custom import, inline task or target.
                using var reader=XmlReader.Create(stream,new XmlReaderSettings
                {
                    DtdProcessing=DtdProcessing.Prohibit,XmlResolver=null,MaxCharactersInDocument=1<<20
                });
                while (reader.Read())
                {
                    if (reader.NodeType==XmlNodeType.Element && reader.Name is "UsingTask" or "Exec" or "Import" or "Target")
                        Issue(file.Path,"Build","Custom "+reader.Name+" requires trust and separate review.","Review");
                    void Check(string raw)
                    {
                        foreach (var part in raw.Split(';',StringSplitOptions.RemoveEmptyEntries|StringSplitOptions.TrimEntries))
                            if (Path.IsPathFullyQualified(part) || part.Contains("$(UserProfile)",StringComparison.OrdinalIgnoreCase))
                            {
                                Issue(file.Path,"Build","Machine-specific path. Verify the input on other computers.","Review");
                                return;
                            }
                    }
                    if (reader.NodeType==XmlNodeType.Text) Check(reader.Value);
                    if (reader.MoveToFirstAttribute())
                    {
                        do {Check(reader.Value);} while (reader.MoveToNextAttribute());
                        reader.MoveToElement();
                    }
                }
            }
            catch(Exception e) when (Recoverable(e) || e is XmlException) {Issue(file.Path,"Build",e.Message);}
        }
    }

    private void InspectModel(string relative,string consumer,bool trace)
    {
        if (!documents.Add(relative)) return;
        try
        {
            string model=ProjectInspection.Source(root,relative);
            if (!trace) return;
            // The format reader already checked every source on a successful
            // pass. On failure collect the individual broken consumer edges.
            Require(metadataBudget>0,"Inspection reached the metadata budget.");
            using var gltf=ProjectInspection.ModelJson(model);
            metadataBudget-=Math.Min(64L<<20,new FileInfo(model).Length);
            foreach (var group in new[]{"buffers","images"})
            {
                if (!gltf.RootElement.TryGetProperty(group,out var entries)) continue;
                foreach (var entry in entries.EnumerateArray())
                {
                    string uri=Text(entry,"uri");
                    if (uri.Length==0 || uri.StartsWith("data:",StringComparison.Ordinal)) continue;
                    try {ProjectInspection.Source(Path.GetDirectoryName(model)!,ProjectInspection.LocalUri(uri));}
                    catch(Exception ex) when (Recoverable(ex)) {Issue(uri,relative,ex.Message);}
                }
            }
        }
        catch(Exception ex) when (Recoverable(ex)) {Issue(relative,consumer,ex.Message);}
    }
    private void Inventory(JsonElement container,string source)
    {
        foreach (var group in new[]{"meshes","materials"})
        {
            if (!container.TryGetProperty(group,out var entries)) continue;
            foreach (var entry in entries.EnumerateArray())
            {
                if (resources.Count>=65536) {truncated=true;return;}
                string id=Text(entry,"id");
                if (!assets.Add(group+"/"+id)) Issue(id,source,"Duplicate "+group+" identity.");
                resources.Add(new(group,id,Text(entry,"name"),Text(entry,"source",source)));
            }
        }
    }
    private void InspectContent(bool trace)
    {
        foreach (var file in new[]{"Assets/Game.library.json","Assets/Game.assets.json"})
        {
            if (!names.Contains(file)) continue;
            try
            {
                using var document=Document(file,32<<20);
                var value=document.RootElement;
                if (Text(value,"cosmicLibrary") is "1" or "2")
                {
                    foreach (var item in value.GetProperty("sources").EnumerateArray())
                    {
                        cancel.ThrowIfCancellationRequested();
                        string source="Assets/"+Text(item,"file");
                        InspectModel(source,file,trace);
                        Inventory(item,source);
                    }
                }
                else if (Text(value,"cosmicAssets") is "1" or "2") Inventory(value,file);
            }
            catch(Exception e) when (Recoverable(e)) {Issue(file,"Asset inventory",e.Message);}
        }
        Scene("Assets/Game.scene.json");
        var levels="Assets/"+LevelLibrary.Manifest;
        if (names.Contains(levels))
        {
            try
            {
                using var document=Document(levels,65536);
                if (Text(document.RootElement,"cosmicLevels")!="1") throw new InvalidDataException("Unrecognized level index.");
                var entries=document.RootElement.GetProperty("levels");
                Require(entries.GetArrayLength()<=128,"Too many levels.");
                foreach (var entry in entries.EnumerateArray())
                    Scene("Assets/"+LevelLibrary.Folder+"/"+LevelLibrary.Leaf(entry.GetProperty("id").GetUInt32()));
            }
            catch(Exception e) when (Recoverable(e)) {Issue(levels,"Levels",e.Message);}
        }
        foreach (var f in files)
        {
            if (f.Role!=FileRole.Shared || f.Directory || f.Path.EndsWith(".gitkeep")) continue;
            if (resources.Count>=65536) {truncated=true;break;}
            string ext=Path.GetExtension(f.Path).ToLowerInvariant();
            string group=ext switch
            {
                ".cs" when f.Path.StartsWith("Editor/") || f.Path.Contains("/Editor/")=>"Editor",
                ".cs"=>"Gameplay",
                ".cui" or ".ctheme" or ".cstyle"=>"UI",
                ".cosanim"=>"Timeline",
                ".cosmat"=>"Material graph",
                ".wav" or ".caudio"=>"Audio",
                ".cosmicprefab"=>"Prefab",
                _ when f.Path.StartsWith("Prefabs/")=>"Prefab",
                _ when f.Path.StartsWith("ProjectSettings/") || f.Path.StartsWith("Settings/")=>"Settings",
                _=>""
            };
            if (group.Length!=0) resources.Add(new(group,"",Path.GetFileName(f.Path),f.Path));
        }
    }

    private void Scene(string relative)
    {
        try
        {
            using var document=Document(relative,64<<20);
            var value=document.RootElement;
            Require(Text(value,"cosmicScene") is "1" or "2" or "3" or "4" or "5","Unknown scene format. No hierarchy decoded.");
            var current=objects.Count;
            var ids=new HashSet<string>();
            foreach (var item in value.GetProperty("objects").EnumerateArray())
            {
                if (objects.Count>=262144) {truncated=true;return;}
                cancel.ThrowIfCancellationRequested();
                string id=Text(item,"id");
                if (!ids.Add(id)) Issue(id,relative,"Duplicate scene object.");
                string consumer=relative+" #"+id;
                var types=new List<string>();
                foreach (var kind in new[]{"camera","mesh","light","body","scripts"})
                    if (item.TryGetProperty(kind,out _)) types.Add(kind);
                objects.Add(new(relative,id,Text(item,"parent","0"),Text(item,"name"),types.ToArray()));
                if (assets.Count==0 || !item.TryGetProperty("mesh",out var mesh)) continue;
                var asset=Text(mesh,"asset");
                if (!assets.Contains("meshes/"+asset)) Issue("Mesh "+asset,consumer,"Mesh ID missing from game assets.");
                if (mesh.TryGetProperty("materials",out var slots))
                    foreach (var material in slots.EnumerateArray())
                        if (!assets.Contains("materials/"+material)) Issue("Material "+material,consumer,"Material ID missing from game assets.");
            }
            for (int i=current;i<objects.Count;i++)
            {
                var item=objects[i];
                if (item.Parent!="0" && !ids.Contains(item.Parent)) Issue("Parent "+item.Parent,relative+" #"+item.Id,"Missing parent object.");
            }
        }
        catch(Exception e) when (Recoverable(e)) {Issue(relative,"Hierarchy",e.Message);}
    }
}
