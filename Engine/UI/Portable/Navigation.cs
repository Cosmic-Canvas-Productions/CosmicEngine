using System.Globalization;
using System.Runtime.InteropServices;

namespace Cosmic.UI;

/// <summary>One activation. Element is the full, expanded template ID.</summary>
public readonly record struct ControlActivation(string Element,int Action);

public sealed partial class GameSurface
{
    private readonly List<ControlActivation> activations=[];
    private int focused=-1,caret;
    private bool navigating;
    public UiInputMode InputMode { get; set; }
    public string? Focused=>focused>=0 ? component.Id(focused) : null;
    public bool HasMenuFocus { get; private set; }
    public int Caret=>focused>=0 && component.Control(focused)==Kind.TextInput ? caret : -1;
    public bool Cancelled {get; private set;}
    public string? Edited {get; private set;}
    public string? Submitted {get; private set;}
    public string Text(string element)=>values[component.Index(element)].Text;

    /// <summary>Focus a named control or clear the current focus with null.</summary>
    public void Focus(string? element)
    {
        int index=element==null ? -1 : component.Index(element);
        if (index>=0 && component.Control(index) is not (Kind.Button or Kind.TextInput))
            throw new ArgumentException("Only a button or text field accepts focus.",nameof(element));
        Select(index,true);
    }
    private void Select(int index,bool navigation)
    {
        focused=index;
        navigating=navigation;
        caret=index<0 ? 0 : values[index].Text.Length;
        if (index<0 || !navigation) return;
        if (LayoutPasses==0) Resize();
        if (ScrollLimit==0) return;
        var target=regions[index].Visible;
        if (target.Y<root.Y || target.Height>=root.Height) ScrollTo(ScrollOffset+target.Y-root.Y);
        else if (target.Bottom>root.Bottom) ScrollTo(ScrollOffset+target.Bottom-root.Bottom);
    }

    private void Edit(MenuCommands commands,ReadOnlySpan<char> input)
    {
        string before=values[focused].Text;
        string text=before;
        if ((commands&MenuCommands.Home)!=0) caret=0;
        if ((commands&MenuCommands.End)!=0) caret=text.Length;
        if ((commands&(MenuCommands.Left|MenuCommands.Right|MenuCommands.Delete|MenuCommands.Backspace))!=0)
        {
            // Operate on text elements, so one Backspace also removes the combining
            // marks or joined emoji that belong to the preceding character.
            int start=0,end=text.Length;
            foreach (int i in StringInfo.ParseCombiningCharacters(text))
            {
                if (i<caret) start=i;
                else if (i>caret) {end=i;break;}
            }
            if ((commands&MenuCommands.Backspace)!=0)
            {
                text=text.Remove(start,caret-start);
                caret=start;
            }
            else if ((commands&MenuCommands.Delete)!=0) text=text.Remove(caret,end-caret);
            else caret=((commands&MenuCommands.Left)!=0)^values[focused].RightToLeft ? start : end;
        }
        if (!input.IsEmpty)
        {
            int room=Math.Min(GameUI.LabelLimit,GameUI.TextLimit-textUnits+before.Length)-text.Length;
            int length=0;
            while (length<input.Length)
            {
                int cluster=StringInfo.GetNextTextElementLength(input[length..]);
                if (length+cluster>room || char.IsControl(input[length])) break;
                length+=cluster;
            }
            if (length>0)
            {
                text=text.Insert(caret,new string(input[..length]));
                caret+=length;
            }
        }
        if (before!=text)
        {
            // Inserting a joiner or removing a separator can merge the two
            // adjacent text elements. Never leave the caret inside one.
            if (caret>0 && caret<text.Length)
            {
                var starts=StringInfo.ParseCombiningCharacters(text);
                int index=Array.BinarySearch(starts,caret);
                if (index<0) caret=~index==starts.Length ? text.Length : starts[~index];
            }
            textUnits+=text.Length-before.Length;
            values[focused]=values[focused] with {Text=text};
            overrides[focused]=true;
            Edited=component.Id(focused);
        }
        if ((commands&MenuCommands.Accept)!=0) Submitted=component.Id(focused);
    }

    /// <summary>Call once each fixed step. Pointer capture stays addressed to its original
    /// control. Keyboard and controller navigation belong to the frontmost attachment.
    /// The returned span is valid until the next call on this surface.</summary>
    public ReadOnlySpan<ControlActivation> Handle(ScriptContext item)
    {
        activations.Clear();
        Cancelled=false;
        Edited=Submitted=null;
        if (LayoutPasses==0) Resize();
        var input=item.Input;
        HasMenuFocus=input.MenuFocus;
        ButtonInput fired=default;
        foreach (var hit in input.Interactions)
        {
            if (!hit.Pressed || hit.Owner!=item.ObjectId || hit.Script!=item.ScriptId ||
                !component.TryIndex(hit.Element,out int index) || values[index].Action!=hit.Action ||
                component.Control(index) is not (Kind.Button or Kind.TextInput)) continue;
            Select(index,false);
            if (hit.Action==0) continue;
            activations.Add(new(hit.Element,hit.Action));
            fired=fired.WithHeld(hit.Action);
        }
        if (!HasMenuFocus) return CollectionsMarshal.AsSpan(activations);
        var commands=input.Menu;
        if (ScrollLimit>0 && input.Pointer.Wheel.Y!=0)
            ScrollTo(ScrollOffset-Math.Clamp(input.Pointer.Wheel.Y,-1024,1024)*48);
        if ((commands&MenuCommands.Cancel)!=0)
        {
            Cancelled=true;
            Select(-1,false);
            return CollectionsMarshal.AsSpan(activations);
        }
        bool editing=focused>=0 && component.Control(focused)==Kind.TextInput;
        if (!editing && (commands&MenuCommands.Home)!=0) Select(Next(),true);
        if (!editing && (commands&MenuCommands.End)!=0) Select(Next(-1,true),true);
        bool backwards=(commands&(MenuCommands.Previous|MenuCommands.Up))!=0 ||
            !editing && (commands&MenuCommands.Left)!=0;
        bool forwards=(commands&(MenuCommands.Next|MenuCommands.Down))!=0 ||
            !editing && (commands&MenuCommands.Right)!=0;
        if (backwards!=forwards) Select(Next(focused,backwards),true);
        if (focused>=0 && component.Control(focused)==Kind.TextInput)
        {
            Edit(commands,input.Text);
            return CollectionsMarshal.AsSpan(activations);
        }
        if ((commands&MenuCommands.Accept)!=0 && focused>=0 && (navigating || InputMode==UiInputMode.Modal))
        {
            int id=values[focused].Action;
            if (!fired.IsHeld(id)) activations.Add(new(component.Id(focused),id));
            fired=fired.WithHeld(id);
        }

        // A shared gameplay action or an explicitly named shortcut activates
        // exactly one instance. Prefer the selected instance, then tree order.
        var buttons=item.Buttons;
        for (int i=-1;i<values.Length;i++)
        {
            int index=i==-1 ? focused : i;
            if (index<0 || component.Control(index)!=Kind.Button) continue;
            ref readonly var value=ref values[index];
            if (fired.IsHeld(value.Action) || !buttons.Pressed(value.Action) ||
                InputMode!=UiInputMode.Shared && !input.Matches(value.Action,value.Shortcut)) continue;
            activations.Add(new(component.Id(index),value.Action));
            fired=fired.WithHeld(value.Action);
            Select(index,false);
        }
        return CollectionsMarshal.AsSpan(activations);
    }
}
