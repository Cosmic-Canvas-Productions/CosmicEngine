using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Automation.Provider;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

// Refreshing a TextBox can enter the Windows text service synchronously
// even when nobody is typing. Show a separate, read-only presentation
// between edits. Keep the system text editor, IME and normal selection
// and undo handling for every real edit.
internal sealed class InspectorValue : Grid
{
    private readonly TextBlock label;
    private readonly Border display;
    private readonly Action submit;
    private readonly string title;
    private TextBox? editor;
    private string original;
    private bool editing;

    internal InspectorValue(string title,string text,Action enter,bool heading=false)
    {
        this.title=title;
        original=text;
        submit=enter;
        Focusable=true;
        Cursor=Cursors.IBeam;
        MinHeight=heading ? 32 : 28;
        ToolTip=title+"    ·    Enter to apply    ·    Esc to revert";
        KeyboardNavigation.SetIsTabStop(this,true);
        KeyboardNavigation.SetTabNavigation(this,KeyboardNavigationMode.Once);
        AutomationProperties.SetName(this,title);
        label=new()
        {
            Text=text,FontSize=heading ? 14 : 12,
            FontWeight=heading ? FontWeights.SemiBold : FontWeights.Normal,
            TextAlignment=heading ? TextAlignment.Left : TextAlignment.Center,
            Margin=new(7,0,7,0),VerticalAlignment=VerticalAlignment.Center,TextTrimming=TextTrimming.CharacterEllipsis
        };
        if (!heading) label.FontFamily=new("Consolas");
        display=new Border { BorderThickness=new(1),CornerRadius=new(4),Child=label };
        display.SetResourceReference(Border.BackgroundProperty,"Field");
        display.SetResourceReference(Border.BorderBrushProperty,"Rule");
        Children.Add(display);
        IsEnabledChanged+=(_,_)=>display.Opacity=IsEnabled ? 1 : .65;
    }

    internal string Text=>editing ? editor!.Text : label.Text;
    internal bool Modified=>Text!=original;

    // Populate a pending value without changing the Esc baseline.
    internal void Propose(string value)
    {
        if (editing) editor!.Text=value;
        else label.Text=value;
    }

    internal void Reset(string value)
    {
        original=value;
        if (editing)
        {
            editing=false;
            editor!.Visibility=Visibility.Collapsed;
            display.Visibility=Visibility.Visible;
        }
        if (label.Text!=value) label.Text=value;
    }

    private TextBox CreateEditor()
    {
        var input=new TextBox
        {
            FontSize=label.FontSize,FontFamily=label.FontFamily,FontWeight=label.FontWeight,
            TextAlignment=label.TextAlignment,MinHeight=MinHeight,ToolTip=ToolTip
        };
        AutomationProperties.SetName(input,title);
        input.GotKeyboardFocus+=(_,_)=>input.SelectAll();
        input.KeyDown+=(_,e)=>
        {
            if (!editing) return;
            if (e.Key==Key.Enter) { e.Handled=true; submit(); }
            if (e.Key==Key.Escape) { e.Handled=true; input.Text=original; input.SelectAll(); }
        };
        Children.Add(input);
        return input;
    }

    internal TextBox BeginEdit()
    {
        if (editing) return editor!;
        if (!IsEnabled) throw new ElementNotEnabledException();
        var input=editor??=CreateEditor();
        // A prior object's value must never be recoverable with Ctrl+Z.
        input.IsUndoEnabled=false;
        try { input.Text=original; }
        finally { input.IsUndoEnabled=true; }
        display.Visibility=Visibility.Collapsed;
        input.Visibility=Visibility.Visible;
        editing=true;
        return input;
    }

    internal void Edit()
    {
        if (!IsEnabled) return;
        var input=BeginEdit();
        input.Focus();
        input.SelectAll();
    }

    protected override void OnGotKeyboardFocus(KeyboardFocusChangedEventArgs e)
    {
        base.OnGotKeyboardFocus(e);
        if (e.NewFocus==this) Edit();
    }

    protected override void OnPreviewMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        base.OnPreviewMouseLeftButtonDown(e);
        if (editing || e.Handled) return;
        Edit();
        e.Handled=true;
    }

    protected override AutomationPeer OnCreateAutomationPeer()=>new FieldPeer(this);

    private sealed class FieldPeer(InspectorValue inputField) : FrameworkElementAutomationPeer(inputField),IValueProvider
    {
        protected override string GetClassNameCore()=>nameof(InspectorValue);
        protected override AutomationControlType GetAutomationControlTypeCore()=>AutomationControlType.Edit;
        public override object? GetPattern(PatternInterface patternInterface)=>
            patternInterface==PatternInterface.Value ? this : base.GetPattern(patternInterface);
        public string Value=>inputField.Text;
        public bool IsReadOnly=>!inputField.IsEnabled;
        public void SetValue(string value)=>inputField.BeginEdit().Text=value;
    }
}
