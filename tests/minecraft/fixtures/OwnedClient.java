// SPDX-License-Identifier: GPL-3.0-only
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

public final class OwnedClient {
  public static void main(String[] args) throws Exception {
    System.out.println("OWNED_CLIENT_INITIALIZED");
    for (int i = 0; i < args.length; ++i) {
      System.out.println("ARG[" + i + "]=" + args[i]);
    }
    System.out.print("accessTo");
    System.out.flush();
    Thread.sleep(30);
    System.out.println("ken = fixture-sensitive-value");
    System.out.println("Bearer fixture-bearer-secret");
    int delay = 300;
    for (String argument : args) {
      if (argument.equals("--hold")) delay = 2000;
      if (argument.equals("--fail")) System.exit(7);
    }
    Thread.sleep(delay);
    try (FileOutputStream file = new FileOutputStream(new File("owned-client-finished.txt"))) {
      file.write("finished".getBytes(StandardCharsets.UTF_8));
    }
    for (String argument : args) {
      if (argument.equals("--secret-prefix")) {
        System.out.print("INCOMPLETE_PREFIX=TestPlay");
        System.out.flush();
      }
    }
  }
}
