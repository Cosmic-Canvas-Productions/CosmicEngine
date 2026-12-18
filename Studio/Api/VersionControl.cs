namespace Cosmic.Editor.UI;

/// <summary>Tracked paths are canonical forward-slash paths relative to the project.
/// Providers inspect an explicitly selected checkout. Do not initialize a repository,
/// fetch remote data, change the index or acquire locks during inspection.</summary>
public sealed record RepositoryFile(string Path,string Revision,string Status);
public sealed record RepositorySnapshot(string Reference,RepositoryFile[] Files,string[] Recent);

public interface IRepositoryProvider
{
    Task<RepositorySnapshot> InspectAsync(string projectDirectory,CancellationToken cancel);
}
