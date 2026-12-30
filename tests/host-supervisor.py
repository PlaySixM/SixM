"""Exercise real standalone packages. Linux needs root in a disposable systemd test environment."""
import datetime
import hashlib
import importlib
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import tomllib
import uuid

repo = Path(__file__).resolve().parents[1]
package = Path(sys.argv[1]).resolve()
win = os.name == "nt"
def run(*args):
    result=subprocess.run(args,capture_output=True,text=True,timeout=60)
    if result.returncode: raise RuntimeError(result.stderr[-1000:])
    return result.stdout
def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        return s.getsockname()[1]

with tempfile.TemporaryDirectory(dir=None if win else "/srv") as scratch:
    root=Path(scratch)
    kit=root/"kit"
    shutil.copytree(package,kit)
    if "--as-shipped" not in sys.argv[2:]:
        shutil.copytree(repo/"deploy/management",kit/"management",dirs_exist_ok=True)
    sys.path.insert(0,str(kit/"management"))
    agent=importlib.import_module("agent")
    worldport,mgmt=port(),port()
    unit=None
    if win:
        if "--as-shipped" not in sys.argv[2:]:
            shutil.copy2(repo/"deploy/hosting/SixM-World.ps1",kit/"hosting/SixM-World.ps1")
        profile=root/"profile"
        def controller(action, *extra):
            return json.loads(run("powershell","-NoProfile","-NonInteractive","-File",kit/"world.ps1",action,"-ProfileRoot",profile,*extra))
        ident=controller("create","-Name","Supervisor QA","-Port",str(worldport))["world"]["id"]
        world=profile/"hosting/worlds"/ident
        controller("start","-Id",ident)
        controller("stop","-Id",ident)
    else:
        world=root/("trial"+secrets.token_hex(4))
        run(sys.executable,kit/"world.py","create",world,"--port",str(worldport))
        unit=Path("/run/systemd/system")/("sixm-world@"+world.name+".service")
        content=(kit/"sixm-world@.service").read_text().replace("/opt/sixm/current",str(kit)).replace("/var/lib/sixm-worlds/%i",str(world)).replace("User=sixm-%i","User=nobody").replace("Group=sixm-%i","Group=nogroup")
        root.chmod(0o755)
        run("chown","-R","nobody:nogroup",world)
        run("runuser","-u","nobody","--","touch",world/".running")
        with unit.open("x") as f: f.write(content)
        run("systemctl","daemon-reload")
    try:
        config=world/"data/server.toml"
        secret="msx_"+secrets.token_urlsafe(32)
        data=config.read_text(encoding="utf-8-sig").replace("enabled = false",f'enabled = true\naddress = "127.0.0.1"\nport = {mgmt}')
        data+='\n[[management_api.keys]]\nname="dashboard"\nsha256="'+hashlib.sha256(secret.encode()).hexdigest()+'"\n[[roles]]\nname="dashboard"\npermissions=["players.list","server.status","resources.list","resources.manage"]\n[access.assignments]\n"api:dashboard"=["dashboard"]\n'
        config.write_text(data,encoding="utf-8")
        private=root/"private";private.mkdir(mode=0o700)
        cfg=dict(worldDirectory=str(world),nativeServerId=tomllib.loads(data)["server"]["id"],nativeCredential=secret,
                 managementPort=mgmt,registrationId="srv_"+"1"*24,credential="test",capabilities=list(agent.OPS),managedResources=["gameplay.lifecycle"])
        native=agent.Native(cfg); sup=agent.Supervisor(cfg,private,native)
        db=sqlite3.connect(":memory:")
        test=agent.Agent(cfg,db,native,sup)
        receipts=[]
        test.send=lambda op,payload: receipts.append((op,payload)) or (dict(accepted=True,state=payload["state"]) if op=="ack" else dict(accepted=True,serverId=test.sid,commands=[]))
        def apply(kind,args=None,ok=True):
            test.poll()
            caps=receipts[-1][1]["capabilities"]
            assert kind in caps,(kind,caps)
            now=datetime.datetime.now(datetime.timezone.utc)
            a=dict(id="act_"+secrets.token_hex(12),kind=kind,args=args or {},actor="sxm_0000000001",state="queued",createdAt=now.isoformat(),expiresAt=(now+datetime.timedelta(seconds=60)).isoformat())
            test.action(a,caps)
            result=receipts[-1][1]
            assert result["state"]==("completed" if ok else "failed"),(kind,result)
            test.poll();caps=receipts[-1][1]["capabilities"]
            test.action(a,caps)
            assert receipts[-1][1]==result
            return result.get("result")
        apply("config.apply",{"maxPlayers":5,"name":"Supervisor Test"})
        apply("config.apply",{"port":1},False)
        apply("host.start",{"unit":"other-world"},False)
        apply("host.start");assert native.status()["capacity"]==5
        apply("resources.list")
        apply("resources.stop",{"id":"outside"},False)
        apply("resources.stop",{"id":"gameplay.lifecycle"})
        apply("resources.start",{"id":"gameplay.lifecycle"})
        apply("resources.restart",{"id":"gameplay.lifecycle"})
        apply("host.restart");apply("host.stop")
        dbpath=sup.database()
        def stamp(value):
            cn=sqlite3.connect(dbpath);cn.execute("CREATE TABLE IF NOT EXISTS fixture(n INTEGER)");cn.execute("INSERT INTO fixture VALUES(?)",(value,));cn.commit();cn.close()
        stamp(1)
        if not win: run("chown","nobody:nogroup",dbpath)
        b=apply("backup.create")["backupId"];stamp(2)
        assert b in apply("backup.list")["backups"]
        apply("backup.restore",{"backupId":"../other-world"},False)
        apply("backup.restore",{"backupId":"0"*32},False)
        apply("backup.restore",{"backupId":b})
        cn=sqlite3.connect(dbpath);assert list(cn.execute("SELECT n FROM fixture"))==[(1,)];cn.close()
        assert len(apply("logs.read")["entries"])<=32
        assert len(apply("backup.list")["backups"])==2
        db.close()
        print("PASS actual start, stop, restart, capacity, resource lifecycle, typed logs, backup, restore, original preservation and terminal receipt replay")
    finally:
        if unit:
            subprocess.run(["systemctl","stop",unit.name],check=False)
            unit.unlink();run("systemctl","daemon-reload")
        elif win:
            controller("stop","-Id",ident)
