using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;

namespace Cosmic.Studio;

internal sealed record Notice(string Source,string Summary,string Color,ulong ObjectId=0);

// A busy simulation can replace the whole history between two UI polls.
// Notify WPF once for the batch. Keep single messages incremental.
internal sealed class NoticeList : ObservableCollection<Notice>
{
    private const int Capacity=256;
    private static readonly PropertyChangedEventArgs count=new(nameof(Count));
    private static readonly PropertyChangedEventArgs items=new("Item[]");
    private static readonly NotifyCollectionChangedEventArgs reset=new(NotifyCollectionChangedAction.Reset);

    internal void Append(Notice line)
    {
        if (Count==Capacity) RemoveAt(0);
        Add(line);
    }

    internal void Append(IReadOnlyList<Notice> batch)
    {
        if (batch.Count==0) return;
        if (batch.Count==1) { Append(batch[0]); return; }
        CheckReentrancy();
        int old=Count;
        int remove=Math.Min(Count,Math.Max(0,Count+batch.Count-Capacity));
        if (Items is List<Notice> list) list.RemoveRange(0,remove);
        else for (int i=0;i<remove;++i) Items.RemoveAt(0);
        for (int i=Math.Max(0,batch.Count-Capacity);i<batch.Count;i++) Items.Add(batch[i]);
        if (Count!=old) OnPropertyChanged(count);
        OnPropertyChanged(items);
        OnCollectionChanged(reset);
    }
}
