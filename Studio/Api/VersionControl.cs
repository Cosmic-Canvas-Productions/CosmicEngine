namespace Cosmic.Editor.UI;

/// <summary>Tracked paths are canonical forward-slash paths relative to the project.
/// Providers inspect an explicitly selected checkout. Do not initialize a repository,
/// fetch remote data, change the index or acquire locks during inspection.</summary>
public sealed record RepositoryFile(string Path,string Revision,string Status);
public sealed record RepositorySnapshot(string Reference,RepositoryFile[] Files,string[] Recent)
{
    /// <summary>Changes between the index and checked-out files, including untracked
    /// paths. Null means the provider reviewed only the index. An empty array
    /// means the provider also checked the working tree and found no changes.</summary>
    public RepositoryFile[]? WorkingTree {get;init;}
    public string? ComparisonNote {get;init;}
}

public interface IRepositoryProvider
{
    Task<RepositorySnapshot> InspectAsync(string projectDirectory,CancellationToken cancel);
}
