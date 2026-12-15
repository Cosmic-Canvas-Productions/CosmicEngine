"""Re-read measurements and check all three dispatch modules used the same game."""

import argparse
import csv
import hashlib
import json
from pathlib import Path
from statistics import median

ORDERS=("012","120","201","210","102","021")
VARIANTS=("Systems","Query","Slots")
STEPS=2160
CYCLE=917


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest().upper()


def read(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def require(ok, label):
    if not ok:
        raise ValueError(label)


def times(fields, name, values, unit):
    values=sorted(values)
    fields[name+unit]=round(median(values),6)
    fields[name+"P99"+unit]=round(values[(len(values)*99-1)//100],6)


def measure(base,row):
    which=row["Variant"]
    run=int(row["Run"])
    file=base/which/f"Run{run}"
    report=json.loads(file.with_suffix(".json").read_bytes())
    warm,rounds,steps,frequency=(report[k] for k in ("Warmup","Rounds","Ticks","Frequency"))
    require(warm==8 and rounds==int(row["Rounds"]) and steps==STEPS and frequency>0 and
            len(report["Cycles"])==warm+rounds and len(report["Elapsed"])==steps*(warm+rounds),"Invalid C# timing count")
    require(all(x["ThreadBytes"]==x["CallbackBytes"]==0 for x in report["Cycles"]), "Managed allocations during ticks")
    cycles=report["Cycles"][warm:]
    fields={"Variant":which, "Run":run, "Rounds":rounds, "Steps":steps*rounds}
    timing=report["Elapsed"][warm*steps:]
    require(min(timing)>=0,"Negative time")
    times(fields,"Scripted",[x*1e6/frequency for x in timing],"Us")
    times(fields,"Start",[x["Start"]*1e6/frequency for x in cycles],"Us")
    times(fields,"Stop",[x["Stop"]*1e6/frequency for x in cycles],"Us")
    fields["StartBytes"]=median(x["StartBytes"] for x in cycles)
    fields["PrivateMiB"]=round(max(x["PrivateBytes"] for x in cycles)/2**20,3)
    stages={k:[] for k in ("flight","event","idle","reset")}
    total=[]
    with file.with_suffix(".csv").open(encoding="utf-8-sig",newline="") as stream:
        for i,item in enumerate(csv.DictReader(stream)):
            require(int(item["Tick"])==i+1 and int(item["Round"])==i//CYCLE and
                    int(item["Measured"])==int(i>=CYCLE*4),f"Native tick gap {run}/{i}")
            require(item["FlecsCalls"]==item["CppCalls"]==item["CppBytes"]=="0",f"Native allocation {run}/{i}")
            if i>=CYCLE*4:
                duration=int(item["Nanoseconds"])
                require(duration>=0, "Negative native duration")
                stages[item["Stage"]].append(duration)
                total.append(duration)
    native=int(row["Probe"])
    require([len(x) for x in stages.values()]==[native*i for i in (885,15,16,1)],"Missing probe cases")
    fields["NativeSteps"]=len(total)
    times(fields,"Native",total,"Ns")
    for stage,values in stages.items():
        times(fields,stage.capitalize(),values,"Ns")
    if row["Image"]:
        require(digest(file.with_suffix(".png"))==row["Image"] and row["World"]==report["Solved"],"Player mismatch")
        frames=read(file.with_name(file.name+"-frames.csv"))
        require(len(frames)==540 and all(int(f["Frame"])==i for i,f in enumerate(frames,1)),"Frame gap")
        steady=[f for f in frames if f["Phase"]=="steady"]
        require(len(steady)==531,"Different warmup or capture sequence")
        times(fields,"Scene",[float(f["SceneMs"])*1000 for f in steady],"Us")
        times(fields,"Frame",[float(f["FrameMs"]) for f in steady],"Ms")
        times(fields,"GPU",[float(f["GpuMs"]) for f in steady],"Ms")
        profile=read(file.with_name(file.name+"-scripts.csv"))
        require(0<len(profile)<=steps and all(int(p["Tick"])==t and p["Mode"]=="Scripts" and
                p["FailedStage"]=="Complete" and int(p["ManagedBytes"])==0
                for t,p in enumerate(profile,steps+1-len(profile))),"Profile tail mismatch")
        fields["ProfileTicks"]=len(profile)
        times(fields,"Profiled",[int(p["TotalNs"])/1000 for p in profile],"Us")
    state=(report["Edit"],report["Solved"],report["Objects"],row["Image"],row["World"],
           digest(base/which/"Switchyard.Game.dll"),rounds,frequency)
    return state,fields


def compare(base):
    jobs=read(base/"Results.csv")
    require(jobs and len(jobs)%3==0, "Incomplete rotation")
    orders=1+max(ORDERS.index(j["Order"]) for j in jobs)
    blocks=1+max(int(j["Block"]) for j in jobs)
    require(orders*blocks*3==len(jobs), "Incomplete rotation")
    results=[]
    reference=None
    for i,job in enumerate(jobs):
        order=ORDERS[(i//3)%orders]
        require(int(job["Run"])==i and int(job["Block"])==i//(orders*3) and job["Order"]==order and
                job["Variant"]==VARIANTS[int(order[i%3])],"Unexpected process order")
        state,obs=measure(base,job)
        if reference is None:
            reference=state
        require(reference==state,"Changed game data, assembly, world, settings or capture")
        results.append(obs)
    return results


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder",type=Path)
    parser.add_argument("output",type=Path)
    args=parser.parse_args()
    rows=compare(args.folder)
    with args.output.open("x",encoding="utf-8",newline="") as stream:
        writer=csv.DictWriter(stream,fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    print(f"Verified {len(rows)} runs, {sum(x['Steps'] for x in rows)} C# and {sum(x['NativeSteps'] for x in rows)} native ticks.")
