# FPAC node on a machine without a desktop: installing and updating

Online version: <http://f6bvp.org/fpac-headless.html>. Version française : `headless-node.fr.md`.

This page is for those who install or update an FPAC node on a machine **without a desktop**: a PC running Ubuntu Server or Debian with no graphical environment, Raspberry Pi OS Lite, a remote machine. There are no windows, no mouse and no browser: everything is done in **text**, usually over SSH from another computer. FPAC needs nothing more.

- New node: read [Before you start](#before-you-start), then [Installing a new node](#installing-a-new-node).
- Node already in service: read [Before you start](#before-you-start), then [Updating a node](#updating-a-node).

## Before you start

**1. Log in.** From your computer (on Windows, in the Terminal):

```
ssh user@192.168.1.50
```

**This line is an example: do not copy it as it is.** Replace:

- `user` with the **user name** (the *login*) chosen when Linux was installed on the node machine. It is neither the name of the machine nor your account on the computer where you type the command. If you forgot it, type `whoami` on the node machine;
- `192.168.1.50` with the **IP address of the node machine** on your local network. It often starts with `192.168.` or `10.`. To find it, look at the list of devices in your router, or plug a screen and a keyboard into the machine for a moment and type `hostname -I` (if several addresses show, take the one of your local network).

For example, if the user is `peter` and the address `192.168.0.23`: `ssh peter@192.168.0.23`

At the first login, answer `yes` to the question about the authenticity of the machine, then type the password of that user. Nothing shows while you type the password: this is normal.

For a machine installed somewhere else, use the public IP address or the Internet name of the site instead. The router there must forward the SSH port to the machine; if that port is not 22, add it: `ssh -p 2222 peter@example.org`.

If SSH does not answer, install it from that keyboard: `sudo apt install openssh-server`.

**2. Check the machine.**

```
uname -r
df -h /
timedatectl
```

- `uname -r` gives the kernel version. It must be **lower than 7.1**: from Linux 7.1 on, the kernel no longer has AX.25 and FPAC cannot work.
- `df -h /`: keep at least 2 GB free.
- `timedatectl` must say `System clock synchronized: yes`.

**3. Work inside `tmux`.** Compiling takes from a few minutes to half an hour. If the SSH link drops meanwhile, the running command is stopped. `tmux` avoids this: the work goes on, even without you.

```
sudo apt update
sudo apt install tmux wget nano
tmux new -s fpac
```

Then type all the commands in that session.

- To leave it without stopping anything: `Ctrl-B`, then `D`.
- To come back to it, even after a lost link: log in again over SSH, then `tmux attach -t fpac`.

## Installing a new node

Have your three callsigns with SSIDs, your ROSE address and the details of a neighbour at hand: see [What you need](http://f6bvp.org/fpac-mini-howto.html#what-you-need) in the mini-HOWTO. Linux is not installed yet? Start with [How to install Linux](http://f6bvp.org/fpac-install-linux.html).

**1. Check the AX.25 kernel modules.** Four lines must show: `ax25`, `rose`, `netrom` and `mkiss`.

```
sudo modprobe -a ax25 rose netrom mkiss
lsmod | grep -E '^(ax25|rose|netrom|mkiss)'
```

**2. Install the AX.25 tools, then FPAC.**

```
sudo mkdir -p /usr/local/src/ax25
cd /usr/local/src/ax25
sudo wget http://f6bvp.org/updAX25.sh
sudo bash ./updAX25.sh
sudo wget http://f6bvp.org/updfpac.sh
sudo bash ./updfpac.sh
```

**3. Configure the node.** The script asks its questions in text and writes the whole configuration:

```
sudo fpac-node-setup
```

**4. Open the UDP port.** In your router, forward the UDP port you chose (10093 by default) to the address of the machine. If the `ufw` firewall is active on the machine (`sudo ufw status`), open the port there too: `sudo ufw allow 10093/udp`.

**5. Tell the neighbours.** The file to send them is on the node. To display it, and copy and paste it into a message:

```
cat /usr/local/etc/ax25/to-send-to-neighbours.txt
```

Or, to fetch it, type this **on your computer**, not on the node, replacing `user` and `192.168.1.50` as for [the SSH login](#before-you-start) (the final dot is part of the command):

```
scp user@192.168.1.50:/usr/local/etc/ax25/to-send-to-neighbours.txt .
```

**6. Start the node and check**, once the neighbours have added your lines:

```
sudo systemctl daemon-reload
sudo systemctl enable --now fpac-node
systemctl status fpac-node
cat /proc/net/rose_neigh
```

From then on the node starts by itself at every boot, with nobody logged in. Try it once with `sudo reboot`: log in again after two minutes and type `systemctl is-active fpac-node`, which must answer `active`.

Each step is explained in the [FPAC mini-HOWTO](http://f6bvp.org/fpac-mini-howto.html).

## Updating a node

The update keeps your configuration and makes a backup first. The node goes on working while FPAC compiles. The messages of the script are in French.

**1. See what would be installed**, without changing anything:

```
cd /usr/local/src/ax25
sudo wget -O maj-fpac.sh http://f6bvp.org/maj-fpac.sh
sudo bash maj-fpac.sh --essai
```

**2. Update**, in the `tmux` session:

```
sudo bash maj-fpac.sh
```

**3. Switch to the new version.** The script does not restart FPAC: the old version is still running. Choose a quiet time, as the links of the node are down for a minute or two.

- If the node was configured by `fpac-node-setup`: `sudo systemctl restart fpac-node`
- If FPAC is started in another way (for instance by your own `myfpac.sh`): `sudo reboot`, provided it starts by itself with the machine.

**Beware:** if you reach the machine **through the node itself** (over radio, AX.25 or ROSE), the restart cuts your link. Come in over the Internet or the local network instead.

**4. Check.**

```
sudo bash maj-fpac.sh --essai
cat /proc/net/rose_neigh
```

The first command must answer « déjà à jour » (already up to date), the second must show your neighbours.

**If something goes wrong**, go back to the previous version, then restart the node as in point 3:

```
sudo bash maj-fpac.sh --annuler
```

**Updating the system.** `sudo apt update && sudo apt upgrade` does not disturb FPAC. Before rebooting on a new kernel, just check that its version is still lower than 7.1: `ls /boot/vmlinuz*`. Do not install an Ubuntu "HWE" kernel or a Debian "backports" kernel.

## Memo without a desktop

| To | Command |
|---|---|
| Edit a file | `sudo nano /usr/local/etc/ax25/fpac.conf` (`Ctrl-O` saves, `Ctrl-X` leaves) |
| Read a long file | `less /var/log/maj-fpac.log` (`Q` leaves) |
| See whether the node runs | `systemctl is-active fpac-node` |
| Follow the learnt routes | `sudo journalctl -f -t fpacrtd` (`Ctrl-C` stops) |
| See the neighbours | `cat /proc/net/rose_neigh` |
| Shut down cleanly | `sudo poweroff` |

**An old PC or a laptop as a node.**

- In the BIOS, set the PC to power on by itself after a power cut (often *Restore on AC Power Loss*).
- On a laptop, avoid sleep when the lid is closed: add `HandleLidSwitch=ignore` under `[Login]` in `/etc/systemd/logind.conf`, then reboot.
- A desktop is installed but not used? `sudo systemctl set-default multi-user.target`, then `sudo reboot`: the machine starts in text mode and frees memory. `sudo systemctl set-default graphical.target` brings the desktop back.
