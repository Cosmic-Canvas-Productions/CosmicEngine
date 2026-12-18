using Avalonia.Controls;
using Cosmic.Editor.UI;

namespace Cosmic.Editor.Avalonia;

/// <summary>Full trust. Only the returned content area is part of the SDK.
/// Return unparented content and release subscriptions on lifetime cancellation.</summary>
public interface IAvaloniaPanel
{
    Control Create(IEditorContext context);
}
