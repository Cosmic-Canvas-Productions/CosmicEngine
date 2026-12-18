using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task GuideTrial(StudioWindow host)
    {
        var guide=host.Guide;
        var s=host.Session;
        var output=s.Options.Check!;
        bool In(string panel)=>host.Dock.Find(panel)?.Selected==panel;
        void Shot(string name)=>StudioWindow.Capture(guide.Root,Path.Combine(output,name+".png"));
        var revision=s.Tools.Status().Revision;
        KeyPress(host.Scene.Area,Key.F1);
        await Flush();
        Require(In("guide") && guide.Search.IsFocused && guide.Topics.ItemCount>20,"F1 failed to open the indexed guide.");
        int count=guide.Topics.ItemCount;
        int code=0;
        var books=new HashSet<string>();
        for (int i=0;i<count;i++)
        {
            guide.Topics.SelectedIndex=i;
            guide.Root.UpdateLayout();
            var current=(GuidePane.Topic)guide.Topics.SelectedItem!;
            books.Add(current.Book);
            var paragraphs=guide.Root.GetVisualDescendants().OfType<SelectableTextBlock>().ToArray();
            Require(paragraphs.Length>=2 && paragraphs.All(x=>x.Bounds.Height>0),"Empty chapter "+current.Title);
            code+=paragraphs.Count(x=>x.FontFamily.Name=="Consolas");
        }
        Require(books.SetEquals(["Studio","Packages","Bellwater"]) && code>=4,"Missing offline resources.");
        guide.Search.Text="___no_topic___";
        await Flush();
        Require(guide.Topics.ItemCount==0,"Unavailable topic was still present.");
        guide.Search.Text="Bellwater crossing";
        await Flush();
        Require(guide.Topics.SelectedItem is GuidePane.Topic{Book:"Bellwater"},"Multi-term results missing.");
        Shot("Bellwater");
        KeyPress(guide.Search,Key.Escape);
        await Flush();
        Require(guide.Topics.ItemCount==count && guide.Topics.SelectedItem is GuidePane.Topic{Title:"Navigate"},
            "Reset did not reach the shortcut reference.");
        Shot("Guide");
        guide.Search.Text="UI Designer";
        await Flush();
        Require(guide.Topics.SelectedItem is GuidePane.Topic{Title:"UI Designer"},"Title did not rank first.");
        host.Dock.Float("guide");
        await Flush();
        var window=(Window)TopLevel.GetTopLevel(guide.Root)!;
        window.Width=410;
        window.Height=600;
        await Flush();
        Require(window!=host && guide.Root.Bounds.Width<620 && guide.Search.Bounds.Width>140,"Narrow guide clipped.");
        Shot("Floating");
        var launch=guide.Root.GetVisualDescendants().OfType<Button>().Single(x=>x.Content as string=="Open UI Designer");
        launch.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        await Flush();
        Require(In("designer") && s.Tools.Status().Revision==revision && !s.Dirty,"Guide changed the project.");
        Console.WriteLine($"Passed {count} offline topics, {code} samples, search, F1, narrow window and command navigation.");
    }
}
