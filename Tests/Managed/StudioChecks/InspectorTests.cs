using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Automation.Provider;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void InspectValues(string root,string bin)
    {
        var scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        var dll=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        using var source=new ScriptSource(dll);
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,null,null,project.Actions,null,source);
        var options=new Options(scene,catalog,null,dll,true,null,null,null,null,false,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools,periodicUpdates:false);
        // Routed keys require a presentation source. Never show the HWND
        // or move focus away from the developer's desktop.
        using var keys=new HwndSource(new HwndSourceParameters("Cosmic inspector tests",1,1){WindowStyle=0});
        void Layout()
        {
            shell.Measure(new Size(1420,840));
            shell.Arrange(new Rect(0,0,1420,840));
            shell.UpdateLayout();
        }
        static IEnumerable<T> Children<T>(DependencyObject root) where T:DependencyObject
        {
            for (int i=0;i<VisualTreeHelper.GetChildrenCount(root);i++)
            {
                var child=VisualTreeHelper.GetChild(root,i);
                if (child is T result) yield return result;
                else foreach (var nested in Children<T>(child)) yield return nested;
            }
        }
        void SendKey(TextBox input,Key key)
        {
            var args=new KeyEventArgs(Keyboard.PrimaryDevice,keys,Environment.TickCount,key)
                { RoutedEvent=Keyboard.KeyDownEvent };
            input.RaiseEvent(args);
            Require(args.Handled,"Unhandled inspector key "+key);
        }
        var panel=(Panel)shell.FindName("Properties");
        InspectorValue Find(string label)=>Children<InspectorValue>(panel)
            .Single(e=>AutomationProperties.GetName(e)==label);
        void Refresh()
        {
            shell.RefreshScene(false);
            Layout();
        }
        string Revision()=>tools.Status().Revision;
        void Undo()
        {
            tools.Undo(Revision());
            Refresh();
        }
        void Apply()=>Children<Button>(panel).Single(b=>b.Content as string=="Apply transform")
            .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        Layout();
        Require(project.State.Selection==1,"Unexpected selected marble");
        var old=project.Find(1);
        var name=Find("Object name");
        Require(name.Text==old.Name && !name.Modified && !Children<TextBox>(name).Any(),"Idle title activated text services");
        var peer=UIElementAutomationPeer.CreatePeerForElement(name)!;
        var provider=(IValueProvider)peer.GetPattern(PatternInterface.Value)!;
        Require(peer.GetAutomationControlType()==AutomationControlType.Edit && !provider.IsReadOnly &&
            provider.Value==old.Name && peer.GetName()=="Object name","Missing accessible name or value");
        const string title="\u03a9   \u6771\u4eac   \U0001f7e0";
        provider.SetValue(title);
        var editor=name.BeginEdit();
        Require(editor.Text==title && name.Modified && editor.IsUndoEnabled,"Did not enter a normal text editor");
        SendKey(editor,Key.Escape);
        Require(!name.Modified && provider.Value==old.Name && project.Find(1).Name==old.Name,"Escape committed a draft");
        editor.Text=title;
        SendKey(editor,Key.Enter);
        Require(project.Find(1).Name==title && !name.Modified && provider.Value==title,"Unicode title was not committed");
        Undo();
        Require(provider.Value==old.Name,"Undo did not update inspector");
        var x=Find("Position X");
        var y=Find("Position Y");
        x.BeginEdit().Text="2.375";
        y.BeginEdit().Text="1.25";
        Require(x.Modified && y.Modified,"Numeric drafts did not survive focus changes");
        Apply();
        var world=project.Find(1);
        Require(world.Local.Translation==new Vector3(2.375f,1.25f,old.Local.Translation.Z)
            && !x.Modified && !y.Modified,"Apply did not update translation");
        Undo();
        Require(old.Local==project.Find(1).Local,"One undo did not restore both axes");
        tools.Select(Revision(),"2");
        Refresh();
        Require(ReferenceEquals(name,Find("Object name")) && name.Text==project.Find(2).Name,
            "Inspector did not switch objects");
        var next=name.BeginEdit();
        Require(!next.CanUndo && !next.CanRedo && next.Text==project.Find(2).Name,"Text history leaked across selection");
        for (int i=0;i<256;i++)
        {
            string label="Revision "+i;
            tools.Rename(Revision(),"2",label);
            Refresh();
            Require(provider.Value==label && !name.Modified,"Stale label");
        }
        Require(next.Visibility==Visibility.Collapsed && next.Text!=provider.Value,"Inactive editor rewrote the text store");
        Require(name.BeginEdit().Text=="Revision 255","Edit did not load the current display value");
        shell.Dispose();
        app.Shutdown();
        Console.WriteLine("Idle fields, accessibility, Unicode rename, Escape, grouped transform, undo, selection history and 256 remote updates passed.");
    }
}
