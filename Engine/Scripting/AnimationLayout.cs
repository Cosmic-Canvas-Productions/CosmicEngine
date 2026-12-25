using System.Reflection;
using System.Reflection.Metadata;
using System.Reflection.PortableExecutable;

namespace Cosmic;

internal sealed record AnimationLayout(ulong[] Controllers,Native.PoolRule[] Pools);

internal sealed partial class ScriptImage
{
    // Resolve the same ScriptAttribute, inherited AnimatedBehaviour and pool
    // sizes used by the dispatcher. Export reads the compiled metadata only.
    // No script assembly, module initializer or game callback runs in Studio.
    internal AnimationLayout AnimationBindings(CancellationToken cancel)
    {
        var bases=new Dictionary<(string Assembly,string Type),(string Assembly,string Type)>();
        var scripts=new SortedDictionary<ulong,((string Assembly,string Type) Type,uint Pool,uint Field)>();
        string runtime=typeof(Behaviour).Assembly.GetName().Name!;
        var animated=(runtime,typeof(AnimatedBehaviour).FullName!);
        var behaviour=(runtime,typeof(Behaviour).FullName!);
        var marker=(runtime,typeof(ScriptAttribute).FullName!);
        foreach (var (assembly,bytes) in managed ?? throw new InvalidOperationException("The build has already loaded"))
        {
            cancel.ThrowIfCancellationRequested();
            using var image=new PEReader(new MemoryStream(bytes,writable:false));
            var metadata=image.GetMetadataReader();

            (string,string) Resolve(EntityHandle handle,int depth=0)
            {
                if (depth>512) throw new InvalidDataException("Cyclic or deeply nested script type");
                if (handle.IsNil) return default;
                if (handle.Kind==HandleKind.TypeSpecification)
                {
                    var specification=metadata.GetTypeSpecification((TypeSpecificationHandle)handle);
                    var signature=metadata.GetBlobReader(specification.Signature);
                    if (signature.ReadSignatureTypeCode()!=SignatureTypeCode.GenericTypeInstance ||
                        signature.ReadSignatureTypeCode()!=SignatureTypeCode.TypeHandle)
                        throw new InvalidDataException("Unsupported generic script base type");
                    return Resolve(signature.ReadTypeHandle(),depth+1);
                }
                string Space(StringHandle ns,StringHandle name)=>metadata.GetString(ns)+"."+metadata.GetString(name);
                if (handle.Kind==HandleKind.TypeDefinition)
                {
                    var type=metadata.GetTypeDefinition((TypeDefinitionHandle)handle);
                    if (!type.IsNested) return (assembly,Space(type.Namespace,type.Name));
                    return (assembly,Resolve(type.GetDeclaringType(),depth+1).Item2+"+"+metadata.GetString(type.Name));
                }
                var reference=metadata.GetTypeReference((TypeReferenceHandle)handle);
                var scope=reference.ResolutionScope;
                if (scope.Kind==HandleKind.TypeReference)
                {
                    var enclosing=Resolve(scope,depth+1);
                    return (enclosing.Item1,enclosing.Item2+"+"+metadata.GetString(reference.Name));
                }
                string source=scope.Kind==HandleKind.AssemblyReference
                    ? metadata.GetString(metadata.GetAssemblyReference((AssemblyReferenceHandle)scope).Name) : assembly;
                return (source,Space(reference.Namespace,reference.Name));
            }

            foreach (var handle in metadata.TypeDefinitions)
            {
                var type=metadata.GetTypeDefinition(handle);
                if (type.BaseType.IsNil) continue;
                var key=Resolve(handle);
                bases.Add(key,Resolve(type.BaseType));
                var parent=type;
                while ((parent.Attributes&TypeAttributes.VisibilityMask)==TypeAttributes.NestedPublic)
                    parent=metadata.GetTypeDefinition(parent.GetDeclaringType());
                if ((parent.Attributes&TypeAttributes.VisibilityMask)!=TypeAttributes.Public) continue;
                foreach (var attributeHandle in type.GetCustomAttributes())
                {
                    var attribute=metadata.GetCustomAttribute(attributeHandle);
                    if (attribute.Constructor.Kind!=HandleKind.MemberReference ||
                        Resolve(metadata.GetMemberReference((MemberReferenceHandle)attribute.Constructor).Parent)!=marker)
                        continue;
                    var value=metadata.GetBlobReader(attribute.Value);
                    if (value.ReadUInt16()!=1) throw new InvalidDataException("Invalid script attribute");
                    ulong id=value.ReadUInt64();
                    ushort named=value.ReadUInt16();
                    uint capacity=0,field=0;
                    int read=0;
                    for (int i=0;i<named;++i)
                    {
                        // ECMA-335 PROPERTY, type, SerString name and typed value.
                        // The compiler may emit these in any declaration order.
                        if (value.ReadByte()!=0x54) throw new InvalidDataException("Invalid script property");
                        byte kind=value.ReadByte();
                        switch (value.ReadSerializedString())
                        {
                            case nameof(ScriptAttribute.PoolSize) when kind==0x08 && (read&1)==0:
                                read|=1;
                                capacity=value.ReadUInt32();
                                break;
                            case nameof(ScriptAttribute.PoolSizeField) when kind==0x09 && (read&2)==0:
                                read|=2;
                                field=value.ReadUInt32();
                                break;
                            case nameof(ScriptAttribute.ControlsTransform) when kind==0x02 && (read&4)==0:
                                read|=4;
                                if (value.ReadByte()>1) throw new InvalidDataException("Invalid script boolean");
                                break;
                            default: throw new InvalidDataException($"Invalid script property on asset {id}");
                        }
                    }
                    if (id==0 || capacity>262144 || field!=0 && capacity==0 ||
                        value.RemainingBytes!=0 || !scripts.TryAdd(id,(key,capacity,field)))
                        throw new InvalidDataException($"Invalid or duplicate script asset {id}");
                }
            }
        }
        var controllers=new List<ulong>();
        var pools=new List<Native.PoolRule>();
        foreach (var (script,entry) in scripts)
        {
            var current=entry.Type;
            int remaining=bases.Count;
            while (current!=animated && current!=behaviour)
                if (remaining--<=0 || !bases.TryGetValue(current,out current))
                    throw new InvalidDataException($"Could not resolve base class of script {script}");
            if (current==animated) controllers.Add(script);
            if (entry.Pool!=0) pools.Add(new() { Script=script,Capacity=entry.Pool,CapacityField=entry.Field });
        }
        return new(controllers.ToArray(),pools.ToArray());
    }
}
