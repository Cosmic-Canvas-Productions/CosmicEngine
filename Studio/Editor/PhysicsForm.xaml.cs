using System.Globalization;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class PhysicsForm : UserControl, IDisposable
{
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private readonly Shell owner;
    private readonly TextBox[] fields;
    private readonly string[] original;
    private bool closed,submitting;
    internal PhysicsSettings? Initial { get; }
    internal bool ResetAll { get; private set; }
    internal ulong Version { get; private set; }
    internal bool Changed
    {
        get
        {
            if (UseScene.IsChecked!=true) return Initial.HasValue;
            if (Initial==null || ResetAll) return true;
            for (int i=0;i<fields.Length;++i)
                if (fields[i].Text!=original[i]) return true;
            return false;
        }
    }

    internal PhysicsForm(Shell owner,string caption,PhysicsSettings? saved)
    {
        this.owner=owner;
        Initial=saved;
        InitializeComponent();
        SceneName.Text=caption;
        fields=[X,Y,Z,Steps,Workers,Pairs,Constraints,Events,Commands,Scratch];
        Display(saved ?? new PhysicsSettings());
        original=fields.Select(field=>field.Text).ToArray();
        UseScene.IsChecked=saved.HasValue;
        foreach (var field in fields) field.TextChanged+=(_,_)=>Edited();
        UseScene.Checked+=(_,_)=>Edited();
        UseScene.Unchecked+=(_,_)=>Edited();
        Earth.Click+=(_,_)=>Gravity(new PhysicsSettings().Gravity);
        Zero.Click+=(_,_)=>Gravity(Vector3.Zero);
        Defaults.Click+=(_,_)=>
        {
            ResetAll=true;
            Display(new PhysicsSettings());
            UseScene.IsChecked=true;
            Edited();
        };
        Submit.Click+=(_,_)=>Apply();
        Dismiss.Click+=(_,_)=>DismissForm();
        PreviewKeyDown+=(_,e)=>
        {
            if (e.Key!=Key.Escape || submitting) return;
            e.Handled=true;
            DismissForm();
        };
        Edited();
    }

    private void Gravity(Vector3 value)
    {
        X.Text=value.X.ToString("R",Inv);
        Y.Text=value.Y.ToString("R",Inv);
        Z.Text=value.Z.ToString("R",Inv);
    }

    private void Display(PhysicsSettings cfg)
    {
        Gravity(cfg.Gravity);
        Steps.Text=cfg.Substeps.ToString(Inv);
        Workers.Text=cfg.Workers.ToString(Inv);
        Pairs.Text=cfg.MaxPairs.ToString(Inv);
        Constraints.Text=cfg.MaxConstraints.ToString(Inv);
        Events.Text=cfg.MaxContactEvents.ToString(Inv);
        Scratch.Text=cfg.ScratchBytes.ToString(Inv);
        Commands.Text=cfg.MaxCommands.ToString(Inv);
    }

    private void Edited()
    {
        ++Version;
        bool save=UseScene.IsChecked==true;
        Inputs.IsEnabled=save;
        Inputs.Opacity=save ? 1 : .53;
        OwnerHint.Text=save ? "The scene supplies physics settings. Scripts can add bodies and must skip Configure." :
            "Scripts can call Configure in OnStart. Otherwise the engine uses its defaults.";
        Memory.Text=uint.TryParse(Scratch.Text,NumberStyles.Integer,Inv,out var bytes) ?
            (bytes/1048576d).ToString("0.###",Inv)+" MiB" : "";
        Feedback.Foreground=(Brush)FindResource("Soft");
        Feedback.Text=!save && Initial.HasValue ? "Applying will remove the saved settings from this scene." :
            !save ? "Enable Save settings in scene to edit these values." :
            ResetAll ? "Applying will replace all settings, including any values changed in the meantime." :
            "One undo restores the previous settings. Save the scene to keep the change.";
        Submit.Content=save ? "Apply settings" : "Remove settings";
        Submit.IsEnabled=Changed && !closed && !submitting;
    }

    private PhysicsSettings? Read()
    {
        if (UseScene.IsChecked!=true) return null;
        static ArgumentException Invalid(TextBox field,string message)
        {
            field.Focus();
            field.SelectAll();
            return new ArgumentException(message);
        }
        static float Axis(TextBox field,string name)
        {
            if (!float.TryParse(field.Text,NumberStyles.Float,Inv,out var value) ||
                !(value>=-10000 && value<=10000))
                throw Invalid(field,"Enter a value from −10,000 to 10,000 for gravity "+name+" using a decimal point.");
            return value;
        }
        static uint Count(TextBox field,string name,uint first,uint last)
        {
            if (!uint.TryParse(field.Text,NumberStyles.Integer,Inv,out var value) || value<first || value>last)
                throw Invalid(field,"Enter a whole number from "+first.ToString("N0",Inv)+" to "+
                    last.ToString("N0",Inv)+" for "+name+".");
            return value;
        }
        return new PhysicsSettings
        {
            Gravity=new(Axis(X,"X"),Axis(Y,"Y"),Axis(Z,"Z")),
            Substeps=Count(Steps,"substeps",1,8),
            Workers=Count(Workers,"workers",1,16),
            MaxPairs=Count(Pairs,"body pairs",64,1048576),
            MaxConstraints=Count(Constraints,"contact constraints",64,262144),
            MaxContactEvents=Count(Events,"contact events",1,1048576),
            MaxCommands=(int)Count(Commands,"commands",1,524288),
            ScratchBytes=Count(Scratch,"scratch bytes",1024,536870912)
        };
    }

    private void Apply()
    {
        if (closed || submitting || !Changed) return;
        submitting=true;
        Submit.IsEnabled=false;
        try
        {
            if (owner.ApplyPhysicsForm(this,Read())) DismissForm();
            else ShowError("No changes applied. Your draft is still here.");
        }
        catch (Exception error) { if (!closed) ShowError(error.Message); }
        finally
        {
            submitting=false;
            if (!closed) Submit.IsEnabled=Changed;
        }
    }

    private void ShowError(string message)
    {
        Feedback.Foreground=new SolidColorBrush(Color.FromRgb(255,176,145));
        Feedback.Text=message;
    }

    private void DismissForm()
    {
        Dispose();
        Window.GetWindow(this)?.Close();
    }

    public void Dispose()
    {
        if (closed) return;
        closed=true;
        owner.EndPhysicsForm(this);
    }
}
