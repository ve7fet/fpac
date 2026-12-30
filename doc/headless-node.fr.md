# Nœud FPAC sur une machine sans bureau : installation et mise à jour

Version en ligne : <http://f6bvp.org/fpac-sans-bureau.html>. English version: `headless-node.md`.

Cette page s'adresse à ceux qui installent ou mettent à jour un nœud FPAC sur une machine **sans bureau** : PC sous Ubuntu Server ou Debian sans environnement graphique, Raspberry Pi OS Lite, machine distante. Il n'y a ni fenêtres, ni souris, ni navigateur : tout se fait en **texte**, le plus souvent par SSH depuis un autre ordinateur. FPAC n'a besoin de rien d'autre.

- Nouveau nœud : lisez [Avant de commencer](#avant-de-commencer), puis [Installer un nouveau nœud](#installer-un-nouveau-nœud).
- Nœud déjà en service : lisez [Avant de commencer](#avant-de-commencer), puis [Mettre à jour un nœud](#mettre-à-jour-un-nœud).

## Avant de commencer

**1. Se connecter.** Depuis votre ordinateur (sous Windows, dans le Terminal) :

```
ssh utilisateur@192.168.1.50
```

**Cette ligne est un exemple : ne la recopiez pas telle quelle.** Remplacez :

- `utilisateur` par le **nom d'utilisateur** (le *login*) choisi en installant Linux sur la machine du nœud. Ce n'est ni le nom de la machine, ni votre compte sur l'ordinateur d'où vous tapez la commande. Si vous l'avez oublié, tapez `whoami` sur la machine du nœud ;
- `192.168.1.50` par l'**adresse IP de la machine du nœud** sur votre réseau local. Elle commence souvent par `192.168.` ou `10.`. Pour la trouver, regardez la liste des appareils de votre box, ou branchez un instant un écran et un clavier sur la machine et tapez `hostname -I` (si plusieurs adresses s'affichent, prenez celle de votre réseau local).

Par exemple, si l'utilisateur est `pierre` et l'adresse `192.168.0.23` : `ssh pierre@192.168.0.23`

À la première connexion, répondez `yes` à la question sur l'authenticité de la machine, puis tapez le mot de passe de cet utilisateur. Rien ne s'affiche pendant la frappe du mot de passe : c'est normal.

Pour une machine installée ailleurs que chez vous, mettez à la place l'adresse IP publique ou le nom Internet du site. La box de ce site doit rediriger le port SSH vers la machine ; si ce port n'est pas le 22, ajoutez-le : `ssh -p 2222 pierre@exemple.org`.

Si SSH ne répond pas, installez-le depuis ce clavier : `sudo apt install openssh-server`.

**2. Vérifier la machine.**

```
uname -r
df -h /
timedatectl
```

- `uname -r` donne la version du noyau. Elle doit être **inférieure à 7.1** : à partir de Linux 7.1, le noyau n'a plus AX.25 et FPAC ne peut pas fonctionner.
- `df -h /` : gardez au moins 2 Go libres.
- `timedatectl` doit indiquer que l'horloge est synchronisée (`System clock synchronized: yes`).

**3. Travailler dans `tmux`.** La compilation dure de quelques minutes à une demi-heure. Si la liaison SSH tombe pendant ce temps, la commande en cours est arrêtée. `tmux` l'évite : le travail continue sur la machine, même sans vous.

```
sudo apt update
sudo apt install tmux wget nano
tmux new -s fpac
```

Tapez ensuite toutes les commandes dans cette session.

- Pour la quitter sans rien arrêter : `Ctrl-B`, puis `D`.
- Pour la retrouver, même après une coupure : reconnectez-vous par SSH, puis `tmux attach -t fpac`.

## Installer un nouveau nœud

Ayez sous la main vos trois indicatifs avec SSID, votre adresse ROSE et les renseignements d'un voisin : voir [Ce qu'il vous faut](http://f6bvp.org/fpac-mini-howto-fr.html#ce-quil-vous-faut) dans le Mini HOWTO. Linux n'est pas encore installé ? Commencez par [Comment installer Linux](http://f6bvp.org/fpac-installer-linux.html).

**1. Vérifier les modules AX.25 du noyau.** Quatre lignes doivent s'afficher : `ax25`, `rose`, `netrom` et `mkiss`.

```
sudo modprobe -a ax25 rose netrom mkiss
lsmod | grep -E '^(ax25|rose|netrom|mkiss)'
```

**2. Installer les outils AX.25, puis FPAC.**

```
sudo mkdir -p /usr/local/src/ax25
cd /usr/local/src/ax25
sudo wget http://f6bvp.org/updAX25.sh
sudo bash ./updAX25.sh
sudo wget http://f6bvp.org/updfpac.sh
sudo bash ./updfpac.sh
```

**3. Configurer le nœud.** Le script pose ses questions en texte et écrit toute la configuration :

```
sudo fpac-node-setup
```

**4. Ouvrir le port UDP.** Dans votre box, redirigez le port UDP choisi (10093 par défaut) vers l'adresse de la machine. Si le pare-feu `ufw` est actif sur la machine (`sudo ufw status`), ouvrez-le aussi : `sudo ufw allow 10093/udp`.

**5. Prévenir les voisins.** Le fichier à leur envoyer est sur la machine du nœud. Pour l'afficher et le copier-coller dans un message :

```
cat /usr/local/etc/ax25/to-send-to-neighbours.txt
```

Ou bien, pour le récupérer, tapez ceci **sur votre ordinateur** et non sur le nœud, en remplaçant `utilisateur` et `192.168.1.50` comme pour [la connexion SSH](#avant-de-commencer) (le point final fait partie de la commande) :

```
scp utilisateur@192.168.1.50:/usr/local/etc/ax25/to-send-to-neighbours.txt .
```

**6. Démarrer le nœud et vérifier**, quand les voisins ont ajouté vos lignes :

```
sudo systemctl daemon-reload
sudo systemctl enable --now fpac-node
systemctl status fpac-node
cat /proc/net/rose_neigh
```

Le nœud démarrera ensuite tout seul à chaque mise en route, sans que personne n'ouvre de session. Essayez-le une fois avec `sudo reboot` : reconnectez-vous après deux minutes et tapez `systemctl is-active fpac-node`, qui doit répondre `active`.

Le détail de chaque étape est dans le [Mini HOWTO FPAC](http://f6bvp.org/fpac-mini-howto-fr.html).

## Mettre à jour un nœud

La mise à jour garde votre configuration et fait d'abord une sauvegarde. Le nœud continue de fonctionner pendant la compilation.

**1. Voir ce qui serait installé**, sans rien modifier :

```
cd /usr/local/src/ax25
sudo wget -O maj-fpac.sh http://f6bvp.org/maj-fpac.sh
sudo bash maj-fpac.sh --essai
```

**2. Mettre à jour**, dans la session `tmux` :

```
sudo bash maj-fpac.sh
```

**3. Passer à la nouvelle version.** Le script ne relance pas FPAC : l'ancienne version tourne encore. Choisissez un moment calme, car les liaisons du nœud sont coupées une ou deux minutes.

- Si le nœud a été configuré par `fpac-node-setup` : `sudo systemctl restart fpac-node`
- Si FPAC est lancé autrement (par exemple par votre propre `myfpac.sh`) : `sudo reboot`, à condition qu'il démarre tout seul avec la machine.

**Attention :** si vous arrivez sur la machine **à travers le nœud lui-même** (par radio, AX.25 ou ROSE), la relance coupe votre liaison. Passez plutôt par Internet ou par le réseau local.

**4. Vérifier.**

```
sudo bash maj-fpac.sh --essai
cat /proc/net/rose_neigh
```

La première commande doit répondre « déjà à jour », la seconde montrer vos voisins.

**En cas de problème**, revenez à la version précédente, puis relancez le nœud comme au point 3 :

```
sudo bash maj-fpac.sh --annuler
```

**Mettre à jour le système.** `sudo apt update && sudo apt upgrade` ne gêne pas FPAC. Avant de redémarrer sur un nouveau noyau, vérifiez seulement que sa version reste inférieure à 7.1 : `ls /boot/vmlinuz*`. N'installez ni noyau « HWE » d'Ubuntu, ni noyau « backports » de Debian.

## Aide-mémoire sans bureau

| Pour | Commande |
|---|---|
| Modifier un fichier | `sudo nano /usr/local/etc/ax25/fpac.conf` (`Ctrl-O` enregistre, `Ctrl-X` quitte) |
| Lire un long fichier | `less /var/log/maj-fpac.log` (`Q` quitte) |
| Voir si le nœud tourne | `systemctl is-active fpac-node` |
| Suivre les routes apprises | `sudo journalctl -f -t fpacrtd` (`Ctrl-C` arrête) |
| Voir les voisins | `cat /proc/net/rose_neigh` |
| Éteindre proprement | `sudo poweroff` |

**Un vieux PC ou un portable comme nœud.**

- Dans le BIOS, réglez le PC pour qu'il se rallume seul après une coupure de courant (souvent *Restore on AC Power Loss*).
- Pour un portable, évitez la mise en veille quand l'écran est fermé : ajoutez `HandleLidSwitch=ignore` sous `[Login]` dans `/etc/systemd/logind.conf`, puis redémarrez.
- Un bureau est déjà installé et ne sert pas ? `sudo systemctl set-default multi-user.target`, puis `sudo reboot` : la machine démarre en texte et libère de la mémoire. `sudo systemctl set-default graphical.target` remet le bureau.
